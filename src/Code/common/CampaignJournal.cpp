#include "CampaignJournal.h"
#include "QuestJournalDisk.h"
#include <charconv>
#include <array>
#include <limits>
#include <stdexcept>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace CampaignJournal
{
namespace
{
// Noncryptographic chained checksum for corruption/divergence detection, NOT authentication.
uint64_t Tag(std::string_view text)
{
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : text) { hash ^= c; hash *= 1099511628211ull; }
    return hash;
}
bool Token(std::string_view value, size_t limit)
{
    if (value.empty() || value.size() > limit) return false;
    for (unsigned char c : value)
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_' && c != '.') return false;
    return true;
}
std::string Hex(std::string_view value)
{
    constexpr char digits[]="0123456789abcdef";
    std::string out;
    out.reserve(value.size()*2);
    for (unsigned char c : value) { out+=digits[c>>4]; out+=digits[c&15]; }
    return out;
}
int Digit(char c) { return c>='0'&&c<='9' ? c-'0' : c>='a'&&c<='f' ? c-'a'+10 : -1; }
bool Unhex(std::string_view v, std::string& out)
{
    if (v.size()%2 || v.size()>3600) return false;
    out.clear();
    for (size_t i=0;i<v.size();i+=2)
    {
        int a=Digit(v[i]), b=Digit(v[i+1]);
        if (a<0||b<0) return false;
        out+=static_cast<char>(a*16+b);
    }
    return true;
}
bool Valid(const Operation& op)
{
    return Token(op.Id,128) && Token(op.Kind,48) && op.Payload.size()<=1800;
}
std::string Encode(const Operation& op, Head parent)
{
    auto body = "op-v1\t"+std::to_string(parent.Revision)+"\t"+std::to_string(parent.Tag)+"\t"+
        op.Id+"\t"+op.Kind+"\t"+Hex(op.Payload);
    return body+"\t"+std::to_string(Tag(body));
}
bool Decode(std::string_view row, Head parent, Operation& op)
{
    std::array<std::string_view,7> f{};
    for (size_t i=0;i+1<f.size();++i)
    {
        auto pos=row.find('\t');
        if (pos==row.npos) return false;
        f[i]=row.substr(0,pos); row.remove_prefix(pos+1);
    }
    f.back()=row;
    if (f[0]!="op-v1" || f[1]!=std::to_string(parent.Revision) || f[2]!=std::to_string(parent.Tag)) return false;
    op.Id=f[3];op.Kind=f[4];
    return Unhex(f[5],op.Payload) && Valid(op);
}
}
// Only the server's ordinary quest-progress path opts in. The worker owns
// immutable copies of encoded rows, never game objects or Journal vectors.
// A protected append waits for the preceding prefix before writing its row.
struct Journal::Writer
{
    struct Row {uint32_t Revision;std::string Record;};
    std::filesystem::path Root;
    uint64_t Campaign;
    mutable std::mutex Mutex;
    std::condition_variable Changed;
    std::deque<Row> Rows;
    uint32_t Written;
    bool Failed{},Stopping{};
    std::thread Thread;

    Writer(const std::filesystem::path& root,uint64_t campaign,uint32_t written)
        :Root(root),Campaign(campaign),Written(written),Thread([this]{Run();}) {}
    ~Writer()
    {
        {std::lock_guard lock(Mutex);Stopping=true;}
        Changed.notify_all();
        Thread.join();
    }
    void Run()
    {
        using namespace std::chrono_literals;
        std::unique_lock lock(Mutex);
        for (;;)
        {
            Changed.wait(lock,[&]{return Stopping||!Rows.empty();});
            if(Rows.empty()) return;
            // Pushing at the back of a deque does not invalidate this reference.
            // Only this worker removes rows; no mutex is held during disk I/O.
            const auto& row=Rows.front();
            lock.unlock();
            bool ok=false;
            try {ok=QuestJournalDisk::Store(Root,Campaign,row.Revision+1,row.Record);}
            catch (...) {}
            lock.lock();
            if(ok)
            {
                Written=row.Revision;
                Rows.pop_front();
                Failed=false;
                Changed.notify_all();
                continue;
            }
            Failed=true;
            Changed.notify_all();
            if(Stopping) return; // no endless retries on shutdown
            Changed.wait_for(lock,250ms,[&]{return Stopping;});
        }
    }
    bool HasRoom() const
    {
        std::lock_guard lock(Mutex);
        return Rows.size()<4096;
    }
    void Enqueue(uint32_t revision,const std::string& record)
    {
        {std::lock_guard lock(Mutex);Rows.push_back({revision,record});}
        Changed.notify_all();
    }
    uint32_t Revision() const
    {
        std::lock_guard lock(Mutex);return Written;
    }
    bool Error() const
    {
        std::lock_guard lock(Mutex);return Failed;
    }
    bool Flush(uint32_t revision)
    {
        using namespace std::chrono_literals;
        std::unique_lock lock(Mutex);
        Changed.wait_for(lock,2s,[&]{return Written>=revision||Failed;});
        return Written>=revision;
    }
    void MarkCommitted(uint32_t revision)
    {
        std::lock_guard lock(Mutex);
        Written=revision;
    }
};

bool Journal::Open(const std::filesystem::path& root, uint64_t campaign, std::string_view profile, bool create)
{
    // Do not discard an outstanding live prefix while switching journals.
    if(m_writer&&!FlushPending()) return false;
    *this=Journal{};
    if (!campaign || !Token(profile,128)) return false;
    try
    {
        m_root=root; m_campaign=campaign;
        const auto manifest="campaign-v1\t"+std::to_string(campaign)+"\t"+std::string(profile);
        const auto dir=root/std::to_string(campaign);
        if (create)
        {
            // Never initialize over an existing directory, even one left incomplete by a crash.
            std::filesystem::create_directories(root);
            if (!std::filesystem::create_directory(dir) || !QuestJournalDisk::Store(root,campaign,1,manifest))
                return false;
        }
        uint32_t total{};
        std::string row;
        if (!QuestJournalDisk::Inspect(root,campaign,total) || !total ||
            !QuestJournalDisk::Read(root,campaign,1,row) || row!=manifest) return false;
        m_heads.push_back({0,Tag(manifest)});
        for (uint64_t seq=2;seq<=total;++seq)
        {
            if (!QuestJournalDisk::Read(root,campaign,static_cast<uint32_t>(seq),row) ||
                Accept(static_cast<uint32_t>(seq-1),row,false)!=Result::Committed)
            {
                *this=Journal{};
                return false;
            }
        }
        m_ready=true;
        return true;
    }
    catch (...) { *this=Journal{};return false; }
}
const Operation* Journal::Find(const std::string& id) const
{
    const auto it=m_ids.find(id);
    return m_ready && it!=m_ids.end() ? &m_operations[it->second-1] : nullptr;
}
Head Journal::Current() const { return m_ready ? m_heads.back() : Head{}; }
Head Journal::DurableCurrent() const
{
    if(!m_ready) return {};
    return m_writer?m_heads[m_writer->Revision()]:m_heads.back();
}
bool Journal::FlushPending()
{return m_ready&&(!m_writer||m_writer->Flush(Current().Revision));}
bool Journal::PendingStorageError() const
{return m_writer&&m_writer->Error();}
std::optional<Head> Journal::At(uint32_t revision) const
{
    if (!m_ready || revision>DurableCurrent().Revision) return {};
    return m_heads[revision];
}
std::optional<std::string> Journal::Export(uint32_t revision) const
{
    if (!m_ready || !revision || revision>DurableCurrent().Revision) return {};
    return m_records[revision-1];
}
Result Journal::Append(Head expected, const Operation& op)
{
    if (!m_ready || !Valid(op)) return Result::Invalid;
    auto it=m_ids.find(op.Id);
    if (it!=m_ids.end())
    {
        if(m_operations[it->second-1]!=op) return Result::Conflict;
        return FlushPending()?Result::Duplicate:Result::StorageError;
    }
    if (expected!=Current() || expected.Revision>=UINT32_MAX-1) return Result::Conflict;
    if(!FlushPending()) return Result::StorageError;
    const auto result=Accept(expected.Revision+1,Encode(op,expected),true);
    if(result==Result::Committed&&m_writer) m_writer->MarkCommitted(Current().Revision);
    return result;
}
Result Journal::AppendDeferred(Head expected,const Operation& op)
{
    // These item rows describe already observed native effects, never an
    // authorization to give or remove an item. Only the durable prefix is
    // exposed to replicas. Wallet/reward/completion/binding stay strict.
    if(!m_ready||!Valid(op)||(op.Kind!="quest-progress-v1"&&op.Kind!="estate-door-v1"&&op.Kind!="live-drop-v1"&&
        op.Kind!="quest-pickup-v1"&&op.Kind!="quest-consumed-v1"&&op.Kind!="quest-consumed-v2")) return Result::Invalid;
    const auto it=m_ids.find(op.Id);
    if(it!=m_ids.end()) return m_operations[it->second-1]==op?Result::Duplicate:Result::Conflict;
    if(expected!=Current()||expected.Revision>=UINT32_MAX-1) return Result::Conflict;
    try
    {
        if(!m_writer) m_writer=std::make_shared<Writer>(m_root,m_campaign,expected.Revision);
        if(!m_writer->HasRoom()) return Result::StorageError;
        auto record=Encode(op,expected);
        const auto result=Accept(expected.Revision+1,record,false);
        if(result!=Result::Committed) return result;
        m_writer->Enqueue(expected.Revision+1,record);
        return Result::Accepted; // not a durable acknowledgement
    }
    catch (...) {m_ready=false;return Result::StorageError;}
}
Result Journal::Import(uint32_t revision, std::string_view record)
{
    if (!m_ready) return Result::Invalid;
    // Replicas never use the deferred writer. Reject accidental mixing.
    if(m_writer) return Result::Invalid;
    return Accept(revision,record,true);
}
Result Journal::ImportExpected(Head previous, Head target, std::string_view record)
{
    if (!m_ready || previous != Current() || previous.Revision >= UINT32_MAX-1 ||
        target.Revision != previous.Revision+1 || record.size()>4096 || target.Tag != Tag(record))
        return Result::Conflict;
    return Import(target.Revision,record);
}
Result Journal::Accept(uint32_t revision, std::string_view record, bool persist)
{
    if (!revision || revision==UINT32_MAX || record.size()>4096 || m_heads.empty()) return Result::Invalid;
    if (revision<=m_records.size())
        return m_records[revision-1]==record ? Result::Duplicate : Result::Conflict;
    if (revision!=m_heads.size()) return Result::Conflict;
    try
    {
        const auto parent=m_heads.back();
        Operation op;
        // Re-encoding checks canonical fields AND the checksum, including the parent tag.
        if (!Decode(record,parent,op) || Encode(op,parent)!=record) return Result::Invalid;
        if (m_ids.contains(op.Id)) return Result::Conflict;
        if (persist && !QuestJournalDisk::Store(m_root,m_campaign,revision+1,record))
            return Result::StorageError;
        m_ids.emplace(op.Id,revision);
        m_operations.push_back(std::move(op));
        m_records.emplace_back(record);
        m_heads.push_back({revision,Tag(record)});
        return Result::Committed;
    }
    catch (...) { m_ready=false;return Result::StorageError; } // reopen, never use partially updated RAM
}
}
