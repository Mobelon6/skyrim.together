#pragma once
#include <DiagnosticSession.h>
#include <zlib.h>
#include <charconv>
#include <array>
#include <limits>
#include <vector>

namespace RuntimeDiagnostics
{
namespace fs=std::filesystem;
inline constexpr uintmax_t MaxLocalReport=64u*1024u*1024u;

inline bool SafeChild(const fs::path& parent,const fs::path& child,bool directory)
{
    std::error_code ec;
    const auto status=fs::symlink_status(child,ec);
    if(ec)return false;
    if(directory?!fs::is_directory(status):!fs::is_regular_file(status))return false;
    const auto actual=fs::canonical(child,ec);
    if(ec)return false;
    const auto base=fs::canonical(parent,ec);
    return !ec&&actual.parent_path()==base;
}
inline uint64_t ParseCapture(std::string_view text)
{
    if(text.empty())return 0;
    uint64_t id{};
    auto r=std::from_chars(text.data(),text.data()+text.size(),id);
    return r.ec==std::errc{}&&r.ptr==text.data()+text.size()?id:0;
}
inline uint64_t DirectoryCapture(const fs::path& dir,std::string_view role)
{
    const auto raw=dir.filename().u8string();
    const std::string name(raw.begin(),raw.end());
    const auto prefix=std::string(role)+"-";
    return name.starts_with(prefix)?ParseCapture(std::string_view(name).substr(prefix.size())):0;
}
// Select only recorder-created directory names; no arbitrary UI path.
// Recovery uses newest modification time, not random capture ID ordering.
// If timestamps tie, refuse rather than silently choose the wrong report.
inline fs::path SelectLocalReport(const fs::path& root,std::string_view role,uint64_t exact,uint64_t excluded)
{
    if(!root.is_absolute()||(role!="client"&&role!="server")||!fs::is_directory(root))return {};
    if(exact)
    {
        if(exact==excluded)return {};
        const auto dir=root/(std::string(role)+"-"+std::to_string(exact));
        const auto file=dir/"Report.tsv";
        return SafeChild(root,dir,true)&&SafeChild(dir,file,false)?file:fs::path{};
    }
    fs::path best;
    fs::file_time_type latest{};
    bool ambiguous=false;
    for(const auto& item:fs::directory_iterator(root))
    {
        const auto id=DirectoryCapture(item.path(),role);
        if(!id||id==excluded||!SafeChild(root,item.path(),true))continue;
        const auto file=item.path()/"Report.tsv";
        if(!SafeChild(item.path(),file,false))continue;
        const auto stamp=fs::last_write_time(file);
        if(best.empty()||stamp>latest){best=file;latest=stamp;ambiguous=false;}
        else if(stamp==latest)ambiguous=true;
    }
    return ambiguous?fs::path{}:best;
}
struct ReportInfo
{
    std::string Role,Capture,Build,Revision;
    bool Complete{};
    std::string Loss{"null"},IoError{"null"};
};
inline std::string_view Field(std::string_view value,std::string_view key)
{
    while(!value.empty())
    {
        const auto end=value.find(';');
        const auto part=value.substr(0,end);
        if(part.starts_with(key)&&part.size()>key.size()&&part[key.size()]=='=')return part.substr(key.size()+1);
        if(end==value.npos)break;
        value.remove_prefix(end+1);
    }
    return {};
}
inline bool Digits(std::string_view s)
{return !s.empty()&&s.size()<=20&&s.find_first_not_of("0123456789")==s.npos;}
inline std::string JsonNumber(std::string_view s)
{
    if(!Digits(s))return "null";
    const auto id=ParseCapture(s);
    if(!id&&s!="0")return "null";
    return std::to_string(id);
}
inline std::string SafeLabel(std::string_view s)
{
    return !s.empty()&&s.size()<=128&&s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")==s.npos?
        std::string(s):"UNKNOWN";
}
inline bool ReadRow(std::string_view row,std::array<std::string_view,5>& parts)
{
    for(size_t i=0;i<4;++i)
    {
        const auto tab=row.find('\t');
        if(tab==row.npos)return false;
        parts[i]=row.substr(0,tab);
        row.remove_prefix(tab+1);
    }
    parts[4]=row;
    return row.find('\t')==row.npos&&Digits(parts[0])&&Digits(parts[1])&&Digits(parts[2])&&!parts[3].empty();
}
// Preserve the exact recorded bytes, including a torn final row. Metadata
// is deliberately conservative; the schema-3 analyzer can inspect all rows.
inline ReportInfo InspectReport(std::string_view text,std::string_view role,uint64_t capture)
{
    constexpr std::string_view header="seq\tunix_ms\tmono_ms\tstage\tevidence\n";
    if(!text.starts_with(header))throw std::runtime_error("invalid header");
    text.remove_prefix(header.size());
    auto end=text.find('\n');
    std::array<std::string_view,5> parts{};
    if(end==text.npos||!ReadRow(text.substr(0,end),parts)||parts[0]!="0"||parts[3]!="BEGIN")
        throw std::runtime_error("missing begin");
    const auto meta=parts[4];
    if(Field(meta,"schema")!="3"||Field(meta,"role")!=role||ParseCapture(Field(meta,"capture"))!=capture)
        throw std::runtime_error("capture mismatch");
    ReportInfo info;
    info.Role=role;info.Capture=std::to_string(capture);
    info.Build=SafeLabel(Field(meta,"build"));
    const auto revision=Field(meta,"source_revision");
    info.Revision=revision.size()==40&&revision.find_first_not_of("0123456789abcdefABCDEF")==revision.npos?
        std::string(revision):"UNKNOWN";
    text.remove_prefix(end+1);
    uint64_t seq=0,mono=ParseCapture(parts[2]);
    bool valid=true,ended=false;
    while(!text.empty())
    {
        end=text.find('\n');
        if(end==text.npos){valid=false;break;}
        const auto row=text.substr(0,end);
        text.remove_prefix(end+1);
        if(!ReadRow(row,parts)){valid=false;continue;}
        const auto next=ParseCapture(parts[0]),time=ParseCapture(parts[2]);
        if(ended||parts[3]=="BEGIN"||next!=seq+1||time<mono)valid=false;
        seq=next;mono=time;
        if(parts[3]=="END")
        {
            ended=true;
            info.Loss=JsonNumber(Field(parts[4],"lost"));
            info.IoError=JsonNumber(Field(parts[4],"io_error"));
        }
    }
    info.Complete=valid&&ended&&info.Loss=="0"&&info.IoError=="0";
    return info;
}

// Standard ZIP32 STORE entries, CRC32 from STR's pinned zlib. Small fixed
// manifest/results plus bounded TSV; no external executable or ZIP DLL.
// ZIP records are little-endian and contain no local paths or timestamps.
class LocalZip
{
    struct Entry {std::string Name;uint32_t Offset{},Size{},Crc{};};
    std::ofstream Out;
    std::vector<Entry> Entries;
    void U16(uint16_t v)
    {const char b[]={static_cast<char>(v),static_cast<char>(v>>8)};Out.write(b,2);}
    void U32(uint32_t v)
    {U16(static_cast<uint16_t>(v));U16(static_cast<uint16_t>(v>>16));}
    uint32_t Offset()
    {
        const auto p=Out.tellp();
        if(p<0||static_cast<uint64_t>(static_cast<std::streamoff>(p))>UINT32_MAX)throw std::runtime_error("ZIP32 size");
        return static_cast<uint32_t>(static_cast<std::streamoff>(p));
    }
    void Name(const Entry& e){Out.write(e.Name.data(),static_cast<std::streamsize>(e.Name.size()));}
public:
    explicit LocalZip(const fs::path& path)
    {
        Out.exceptions(std::ios::badbit|std::ios::failbit);
        Out.open(path,std::ios::binary|std::ios::out|std::ios::trunc);
    }
    void Add(std::string name,std::string_view bytes)
    {
        if(name.empty()||name.size()>UINT16_MAX||bytes.size()>MaxLocalReport||Entries.size()>=16)
            throw std::runtime_error("ZIP entry limit");
        Entry e{std::move(name),Offset(),static_cast<uint32_t>(bytes.size()),
            static_cast<uint32_t>(crc32(0,reinterpret_cast<const Bytef*>(bytes.data()),static_cast<uInt>(bytes.size())))};
        U32(0x04034b50);U16(20);U16(0);U16(0);U16(0);U16(33);
        U32(e.Crc);U32(e.Size);U32(e.Size);U16(static_cast<uint16_t>(e.Name.size()));U16(0);
        Name(e);Out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        Entries.push_back(std::move(e));
    }
    void Finish()
    {
        const auto start=Offset();
        for(const auto& e:Entries)
        {
            U32(0x02014b50);U16(20);U16(20);U16(0);U16(0);U16(0);U16(33);
            U32(e.Crc);U32(e.Size);U32(e.Size);U16(static_cast<uint16_t>(e.Name.size()));
            U16(0);U16(0);U16(0);U16(0);U32(0);U32(e.Offset);Name(e);
        }
        const auto size=Offset()-start;
        U32(0x06054b50);U16(0);U16(0);
        U16(static_cast<uint16_t>(Entries.size()));U16(static_cast<uint16_t>(Entries.size()));
        U32(size);U32(start);U16(0);
        Out.flush();Out.close();
    }
};

inline fs::path ExportLocalReport(const fs::path& root,std::string_view role,uint64_t exact,uint64_t excluded)
{
    const auto report=SelectLocalReport(root,role,exact,excluded);
    if(report.empty())throw std::runtime_error("report missing or ambiguous");
    const auto size=fs::file_size(report);
    if(!size||size>MaxLocalReport)throw std::runtime_error("report size limit");
    std::string bytes(static_cast<size_t>(size),'\0');
    {
        std::ifstream in(report,std::ios::binary);
        in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        if(!in||static_cast<size_t>(in.gcount())!=bytes.size())throw std::runtime_error("report read failed");
    }
    const auto capture=DirectoryCapture(report.parent_path(),role);
    const auto info=InspectReport(bytes,role,capture);
    const std::string entry=role=="server"?"Server/Report.tsv":"Client-A/Report.tsv";
    const std::string source="{\"role\":\""+info.Role+"\",\"capture\":\""+info.Capture+
        "\",\"build\":\""+info.Build+"\",\"source_revision\":\""+info.Revision+"\",\"file\":\""+entry+
        "\",\"complete\":"+(info.Complete?"true":"false")+",\"lost\":"+info.Loss+",\"io_error\":"+info.IoError+"}";
    const std::string manifest="{\"schema_version\":3,\"scope\":\"local_only\",\"sources\":["+source+
        "],\"missing_sources\":"+(role=="server"?"[\"Client-A\",\"Client-B\"]":"[\"Client-B\",\"Server\"]")+
        ",\"crash_stack\":\"not_included\",\"raw_logs\":false,\"memory_dump\":false}";
    const std::string results="{\"schema_version\":3,\"status\":\""+std::string(info.Complete?"NOT_VERIFIED":"INCOMPLETE")+
        "\",\"analysis_pending\":true,\"scope\":\"local_only\",\"sources\":["+source+
        "],\"findings\":[],\"note\":\"Analyze the Report.tsv; empty findings do not establish success.\"}";
    const auto exports=root/"Exports";
    fs::create_directory(exports);
    if(!SafeChild(root,exports,true))throw std::runtime_error("unsafe export directory");
    const auto dir=exports/(info.Role+"-"+info.Capture+"-"+std::to_string(WallTime()));
    if(!fs::create_directory(dir))throw std::runtime_error("export directory exists");
    const auto temp=dir/"Report.partial",final=dir/"STM-Diagnostics.zip";
    try
    {
        LocalZip zip(temp);
        zip.Add("Manifest.json",manifest);
        zip.Add("Results.json",results);
        zip.Add("MODEL-README.md",
            "# STM diagnostics (schema 3)\nLocal opt-in capture only. Use Report.tsv and Manifest.json; "
            "no peer or remote server transfer occurred. Missing END, loss or malformed rows are incomplete. "
            "Read per-source sequence and recorded revision. Manual observations, requests and ACKs are not gameplay PASS. "
            "Analyze the structured events with the schema-3 developer analyzer or directly; no crash stack/dump is included. "
            "Review report content (including notes and plugin names) before sharing.\n");
        zip.Add(entry,bytes);
        zip.Finish();
        fs::rename(temp,final);
        return final;
    }
    catch(...)
    {
        std::error_code ec;
        fs::remove(temp,ec);fs::remove(dir,ec);
        throw;
    }
}
enum class ExportState { Idle, Working, Complete, Failed };
class ExportJob
{
    std::atomic<ExportState> Status{ExportState::Idle};
    std::mutex Mutex;
    std::filesystem::path Result;
    std::thread Worker;
public:
    ~ExportJob(){if(Worker.joinable())Worker.join();}
    ExportState GetState()const noexcept{return Status.load();}
    fs::path Path()
    {std::lock_guard lock(Mutex);return Result;}
    // Called only by the local control thread. Worker owns filesystem work.
    bool Start(fs::path root,std::string role,uint64_t exact=0,uint64_t excluded=0) noexcept
    {
        if(GetState()==ExportState::Working)return false;
        try
        {
            if(Worker.joinable())Worker.join();
            {std::lock_guard lock(Mutex);Result.clear();}
            Status=ExportState::Working;
            Worker=std::thread([this,root=std::move(root),role=std::move(role),exact,excluded]{
                try
                {
                    auto path=ExportLocalReport(root,role,exact,excluded);
                    {std::lock_guard lock(Mutex);Result=std::move(path);}
                    Status=ExportState::Complete;
                }
                catch(...){Status=ExportState::Failed;}
            });
            return true;
        }
        catch(...){Status=ExportState::Failed;return false;}
    }
};
inline ExportJob& LocalExporter(){static auto* job=new ExportJob;return *job;}
}
