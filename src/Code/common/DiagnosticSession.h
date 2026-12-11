#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace RuntimeDiagnostics
{
// Shared writer/archive limit: every normally closed report must fit the
// existing local ZIP and diagnostic transfer size budget.
inline constexpr uintmax_t MaxLocalReport=64u*1024u*1024u;
enum class State { Idle, Starting, Recording, Stopping, Complete, Incomplete, Failed };
constexpr bool Accepts(State s) noexcept {return s==State::Starting||s==State::Recording;}
inline std::string Clean(std::string_view text)
{
    std::string out(text.substr(0,4096));
    for(auto& c:out)if(c=='\t'||c=='\n'||c=='\r'||c=='\0')c=' ';
    return out;
}
inline int64_t WallTime() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
inline int64_t MonoTime() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Only explicitly reviewed current messages; no raw chat, connect arguments,
// names, credentials or arbitrary packet contents.
inline bool Relevant(std::string_view s) noexcept
{
    for(auto prefix:{"STM trade ContainerMenu open refused:","STM trade escrow ",
        "STM drop ","STM quest ","STM corpse ","STM world boundary:",
        "STM world reloaded on existing server session ",
        "Cancelled leveled conform:"})
        if(s.starts_with(prefix))return true;
    return false;
}
// Parse only the exact existing STR crash-handler messages. Never copy
// an address, arbitrary log payload, filesystem path, or memory dump.
// An access violation noticed by a vectored handler is not proof of CTD.
inline std::string CrashEvidence(std::string_view text)
{
    constexpr std::string_view prefix="VectoredExceptionHandler: exception code is ";
    if(text=="VectoredExceptionHandler: crash occurred!")return "kind=exception_handler_entered";
    if(text=="VectoredExceptionHandler: coredump may have failed.")return "kind=dump_may_have_failed";
    if(text=="VectoredExceptionHandler: coredump created -> flush logs.")return "kind=dump_reported_created";
    if(text=="VectoredExceptionHandler: UnhandledExceptionFilter() workaround triggered.")return "kind=external_filter_invoked";
    if(!text.starts_with(prefix))return {};
    text.remove_prefix(prefix.size());
    const auto end=text.find(", at address ");
    if(end==text.npos)return {};
    const auto code=text.substr(0,end);
    const auto flagPos=text.find(", flags ",end);
    if(flagPos==text.npos)return {};
    auto flags=text.substr(flagPos+8);
    while(!flags.empty()&&flags.back()==' ')flags.remove_suffix(1);
    const auto hex=[](std::string_view v){
        return !v.empty()&&v.size()<=8&&v.find_first_not_of("0123456789abcdefABCDEF")==v.npos;
    };
    if(!hex(code)||!hex(flags))return {};
    return "kind=exception_observed code="+std::string(code)+" flags="+std::string(flags);
}
inline std::string SourceRevision(const std::filesystem::path& marker)
{
    if(marker.empty())return "UNKNOWN";
    std::ifstream in(marker,std::ios::binary);
    char bytes[43]{};
    in.read(bytes,42);
    std::string value(bytes,static_cast<size_t>(in.gcount()));
    if(!value.empty()&&value.back()=='\n')value.pop_back();
    if(!value.empty()&&value.back()=='\r')value.pop_back();
    return value.size()==40&&value.find_first_not_of("0123456789abcdefABCDEF")==std::string::npos?
        value:"UNKNOWN";
}
// Donor recorder adapted to current independent process lifetime. The single
// control thread starts/stops; producers may run on any thread. Only the
// writer opens, writes, flushes or closes the diagnostic file.
class Session
{
    std::mutex Mutex;
    std::condition_variable Changed;
    std::deque<std::string> Rows;
    std::thread Writer;
    std::atomic<State> Status{State::Idle};
    std::atomic<uint64_t> Capture{};
    std::filesystem::path Report;
    uint64_t Sequence{},Lost{};
    static constexpr size_t Capacity=4096;
    static constexpr size_t Batch=64;
    static constexpr size_t EndReserve=512; // bounded sequence/time/loss and fixed END fields

    static std::string Row(uint64_t seq,std::string_view stage,std::string_view evidence)
    {
        return std::to_string(seq)+"\t"+std::to_string(WallTime())+"\t"+
            std::to_string(MonoTime())+"\t"+Clean(stage)+"\t"+Clean(evidence)+"\n";
    }
    void Run(std::filesystem::path root,std::string role,std::string build,
             std::filesystem::path revision,uint64_t id,int64_t beginWall,int64_t beginMono) noexcept
    {
        try
        {
            std::filesystem::create_directories(root);
            auto dir=root/(role+"-"+std::to_string(id));
            if(!std::filesystem::create_directory(dir))throw std::runtime_error("diagnostic directory already exists");
            auto path=dir/"Report.tsv";
            std::ofstream out;
            out.exceptions(std::ios::badbit|std::ios::failbit);
            out.open(path,std::ios::binary|std::ios::out);
            {
                std::lock_guard lock(Mutex);
                Report=path;
            }
            constexpr std::string_view header="seq\tunix_ms\tmono_ms\tstage\tevidence\n";
            const auto begin="0\t"+std::to_string(beginWall)+"\t"+std::to_string(beginMono)+"\tBEGIN\t"+
                Clean("schema=3;role="+role+";capture="+std::to_string(id)+
                ";build="+build+";source_revision="+SourceRevision(revision))+"\n";
            out<<header<<begin;
            out.flush();
            uintmax_t written=header.size()+begin.size();
            uint64_t sizeLost=0;
            bool capped=false;
            std::unique_lock lock(Mutex);
            if(Status.load()==State::Starting)Status=State::Recording;
            for(;;)
            {
                Changed.wait(lock,[&]{return Status.load()==State::Stopping||!Rows.empty();});
                if(Rows.empty()&&Status.load()==State::Stopping)
                {
                    const auto lost=Lost+sizeLost;
                    const auto end=++Sequence;
                    lock.unlock();
                    out<<Row(end,"END","lost="+std::to_string(lost)+";io_error=0"+
                        (capped?";size_limit=1":""));
                    out.flush();
                    out.close();
                    Status=lost?State::Incomplete:State::Complete;
                    return;
                }
                std::deque<std::string> batch;
                while(!Rows.empty()&&batch.size()<Batch)
                {
                    batch.push_back(std::move(Rows.front()));
                    Rows.pop_front();
                }
                lock.unlock();
                // Retain a whole-row prefix, reserve the END record, and
                // account for every omitted row. No game-thread disk access,
                // forced stop, file rotation or loss of the recorded prefix.
                bool wrote=false;
                for(const auto& row:batch)
                {
                    if(capped||row.size()>MaxLocalReport-EndReserve-written)
                    {
                        capped=true;++sizeLost;
                        continue;
                    }
                    out<<row;written+=row.size();wrote=true;
                }
                if(wrote)out.flush();
                lock.lock();
            }
        }
        catch(...)
        {
            std::lock_guard lock(Mutex);
            Rows.clear();
            Status=State::Failed;
        }
    }
public:
    ~Session(){Stop();Wait();}
    State GetState()const noexcept{return Status.load();}
    bool Accepting()const noexcept{return Accepts(GetState());}
    uint64_t Id()const noexcept{return Capture.load();}
    std::filesystem::path Path()
    {
        std::lock_guard lock(Mutex);
        return Report;
    }
    uint64_t Start(const std::filesystem::path& root,std::string_view role,
                   std::string_view build,const std::filesystem::path& revision={}) noexcept
    {
        try
        {
            if(Accepting()||GetState()==State::Stopping)return 0;
            Wait(); // a previous terminal writer has already closed its file
            if(!root.is_absolute()||(role!="client"&&role!="server"))
            {
                std::lock_guard lock(Mutex);
                Report.clear();Capture=0;Status=State::Failed;
                return 0;
            }
            std::random_device random;
            const uint64_t id=(uint64_t(random())<<32)|uint64_t(random());
            if(!id){Status=State::Failed;return 0;}
            const auto beginWall=WallTime(),beginMono=MonoTime();
            {
                std::lock_guard lock(Mutex);
                Rows.clear();Report.clear();Sequence=Lost=0;
                Capture=id;Status=State::Starting;
            }
            Writer=std::thread([this,root,role=std::string(role),build=Clean(build),revision,id,beginWall,beginMono]{
                Run(root,role,build,revision,id,beginWall,beginMono);
            });
            return id;
        }
        catch(...)
        {
            std::lock_guard lock(Mutex);
            Rows.clear();Status=State::Failed;
            return 0;
        }
    }
    void Record(std::string_view stage,std::string_view evidence) noexcept
    {
        if(!Accepting())return;
        const auto id=Id();
        std::lock_guard lock(Mutex);
        if(!Accepting()||Id()!=id)return;
        if(Rows.size()>=Capacity){++Lost;return;}
        try
        {
            Rows.push_back(Row(++Sequence,stage,evidence));
            Changed.notify_one();
        }
        catch(...){++Lost;}
    }
    void Stop() noexcept
    {
        std::lock_guard lock(Mutex);
        if(!Accepting())return;
        Status=State::Stopping;
        Changed.notify_one();
    }
    // Shutdown/tests only, never on a running game's update thread.
    void Wait() noexcept
    {
        if(Writer.joinable())Writer.join();
    }
};
// Process lifetime: a log sink may still be invoked during shutdown.
inline Session& Recorder(){static auto* instance=new Session;return *instance;}
template<class F> void RecordLazy(std::string_view stage,F&& evidence) noexcept
{
    try{auto& r=Recorder();if(r.Accepting())r.Record(stage,evidence());}
    catch(...){}
}
}
