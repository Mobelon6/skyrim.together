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
inline fs::path SelectLocalReport(const fs::path& root,std::string_view role,uint64_t exact,uint64_t excluded,
    fs::file_time_type before=fs::file_time_type::max())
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
        if(stamp>=before)continue;
        if(best.empty()||stamp>latest){best=file;latest=stamp;ambiguous=false;}
        else if(stamp==latest)ambiguous=true;
    }
    return ambiguous?fs::path{}:best;
}
struct ReportInfo
{
    std::string Role,Capture,Build,Revision;
    bool Complete{},Ended{};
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
    info.Ended=ended;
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

// Read only explicitly selected recorder files. All calls run on the export worker.
struct ArchiveReport
{
    ReportInfo Info;
    std::string Bytes;
};
inline ArchiveReport LoadLocalReport(const fs::path& root,std::string_view role,uint64_t exact,uint64_t excluded=0)
{
    const auto report=SelectLocalReport(root,role,exact,excluded);
    if(report.empty())throw std::runtime_error("report missing or ambiguous");
    const auto size=fs::file_size(report);
    if(!size||size>MaxLocalReport)throw std::runtime_error("report size limit");
    std::string bytes(static_cast<size_t>(size),'\0');
    std::ifstream in(report,std::ios::binary);
    in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if(!in||static_cast<size_t>(in.gcount())!=bytes.size())throw std::runtime_error("report read failed");
    auto info=InspectReport(bytes,role,DirectoryCapture(report.parent_path(),role));
    return {std::move(info),std::move(bytes)};
}
template<class F> void EachReportRow(std::string_view bytes,F&& f)
{
    const auto header=bytes.find('\n');
    if(header==bytes.npos)return;
    bytes.remove_prefix(header+1);
    uint64_t line=1;
    while(!bytes.empty())
    {
        const auto end=bytes.find('\n');
        if(end==bytes.npos)break;
        std::array<std::string_view,5> parts{};
        ++line;
        if(ReadRow(bytes.substr(0,end),parts))f(parts,line);
        bytes.remove_prefix(end+1);
    }
}
inline std::string_view SpaceField(std::string_view text,std::string_view key)
{
    std::string_view result;
    bool seen=false;
    while(!text.empty())
    {
        const auto end=text.find(' ');
        const auto part=text.substr(0,end);
        if(part.starts_with(key)&&part.size()>key.size()&&part[key.size()]=='=')
        {
            if(seen)return {};
            result=part.substr(key.size()+1);seen=true;
        }
        if(end==text.npos)break;
        text.remove_prefix(end+1);
    }
    return result;
}
struct CaptureLink {uint64_t Client{},Server{},Player{};};
inline CaptureLink ClientLink(const ArchiveReport& client)
{
    CaptureLink link;
    unsigned count=0;
    EachReportRow(client.Bytes,[&](const auto& p,uint64_t){
        if(p[3]!="server_link")return;
        ++count;
        link={ParseCapture(SpaceField(p[4],"client_capture")),
              ParseCapture(SpaceField(p[4],"server_capture")),
              ParseCapture(SpaceField(p[4],"player"))};
    });
    if(count!=1||link.Client!=ParseCapture(client.Info.Capture)||!link.Server||!link.Player)return {};
    return link;
}
inline uint64_t JoinedParty(const ArchiveReport& server,const CaptureLink& link)
{
    if(!link.Client||!link.Server||!link.Player||link.Server!=ParseCapture(server.Info.Capture))return 0;
    uint64_t party=0;
    unsigned count=0;
    EachReportRow(server.Bytes,[&](const auto& p,uint64_t){
        if(p[3]!="participant_join"||ParseCapture(SpaceField(p[4],"client_capture"))!=link.Client)return;
        ++count;
        if(ParseCapture(SpaceField(p[4],"server_capture"))==link.Server&&
           ParseCapture(SpaceField(p[4],"player"))==link.Player)
            party=ParseCapture(SpaceField(p[4],"party"));
    });
    return count==1?party:0;
}
inline bool Compatible(const ArchiveReport& a,const ArchiveReport& b)
{
    return a.Info.Build!="UNKNOWN"&&a.Info.Revision!="UNKNOWN"&&
        a.Info.Build==b.Info.Build&&a.Info.Revision==b.Info.Revision&&a.Info.Capture!=b.Info.Capture;
}
inline bool LinkedServer(const ArchiveReport& client,const ArchiveReport& server)
{
    return client.Info.Role=="client"&&server.Info.Role=="server"&&
        Compatible(client,server)&&JoinedParty(server,ClientLink(client))!=0;
}
// Assembly accepts only sources independently authorized by the caller.
// Membership and revision validation are NOT permission to transmit reports.
// Refuse ambiguous identities; do not infer overlap from wall clocks.
inline bool LinkedDuo(const ArchiveReport& a,const ArchiveReport& b,const ArchiveReport& server)
{
    if(!LinkedServer(a,server)||!LinkedServer(b,server)||!Compatible(a,b))return false;
    const auto first=ClientLink(a),second=ClientLink(b);
    if(first.Player==second.Player||JoinedParty(server,first)!=JoinedParty(server,second))return false;
    unsigned count=0;
    bool scopeEnded=false,overlap=false;
    bool firstActive=false,secondActive=false;
    EachReportRow(server.Bytes,[&](const auto& p,uint64_t){
        if(p[3]=="capture_scope_end"){scopeEnded=true;firstActive=secondActive=false;}
        if(p[3]!="participant_join"&&p[3]!="participant_left")return;
        const auto id=ParseCapture(SpaceField(p[4],"client_capture"));
        const bool joining=p[3]=="participant_join";
        if(joining)++count;
        if(id==first.Client)firstActive=joining;
        if(id==second.Client)secondActive=joining;
        overlap=overlap||(firstActive&&secondActive);
    });
    return count==2&&overlap&&!scopeEnded;
}
inline std::string SourceJson(const ReportInfo& info,std::string_view entry)
{
    return "{\"role\":\""+info.Role+"\",\"capture\":\""+info.Capture+
        "\",\"build\":\""+info.Build+"\",\"source_revision\":\""+info.Revision+"\",\"file\":\""+std::string(entry)+
        "\",\"complete\":"+(info.Complete?"true":"false")+",\"end_observed\":"+(info.Ended?"true":"false")+
        ",\"lost\":"+info.Loss+",\"io_error\":"+info.IoError+"}";
}
// Compact native summary; the full developer analyzer remains the detailed
// rule engine. Only exact outcomes and references, never whole-scenario PASS.
inline std::string NativeSummary(const ArchiveReport& report,std::string_view entry)
{
    std::string out;
    unsigned count=0,omitted=0;
    EachReportRow(report.Bytes,[&](const auto& p,uint64_t line){
        const auto stage=p[3],fields=p[4];
        std::string_view status;
        const auto value=[&](std::string_view key){return SpaceField(fields,key);};
        const auto boolean=[&](std::string_view key){
            const auto v=value(key);
            return v=="true"?std::string_view("PASS_OBSERVED"):v=="false"?std::string_view("FAIL_OBSERVED"):std::string_view("INCOMPLETE");
        };
        if(stage=="user_problem"||stage=="scenario_problem")status="USER_REPORTED_FAIL";
        else if(stage=="scenario_result")
        {
            const auto v=value("status");
            if(v=="USER_OBSERVED"||v=="USER_REPORTED_FAIL"||v=="NOT_RUN"||v=="INCOMPLETE")status=v;
        }
        else if(report.Info.Role=="client"&&stage=="named_save_result")
        {
            if(value("accepted")=="false"||value("files_confirmed")=="false")status="FAIL_OBSERVED";
            else if(value("accepted")=="true"&&value("files_confirmed")=="true")status="PASS_OBSERVED";
            else status="INCOMPLETE";
        }
        else if(report.Info.Role=="client"&&stage=="container_native_snapshot")status=boolean("applied");
        else if(report.Info.Role=="client"&&stage=="personal_assignment")status=boolean("confirmed");
        else if(report.Info.Role=="client"&&stage=="trade_grant_result")
        {
            const auto a=value("actual"),e=value("expected");
            status=Digits(a)&&Digits(e)?(a==e?"PASS_OBSERVED":"FAIL_OBSERVED"):"INCOMPLETE";
        }
        else if(stage=="crash_evidence"||(stage=="native"&&!CrashEvidence(fields).empty()))
            status="NOT_VERIFIED"; // exception observed, not necessarily a fatal crash
        else if(stage=="world_reload_timeout")status="BLOCKED";
        else if(stage=="npc_spawn_unavailable"||stage=="home_build_remote_unresolved")status="BLOCKED";
        else if((stage=="quest_stage_native"||stage=="native_load_return"||stage=="native_save_return")&&
                value("accepted")=="false")status="BLOCKED";
        if(status.empty())return;
        if(count>=512){++omitted;return;}
        if(count++)out+=",";
        // Never place user-provided text directly into JSON. Exact evidence
        // is preserved in the TSV at the cited sequence and physical line.
        out+="{\"code\":\""+SafeLabel(stage)+"\",\"status\":\""+std::string(status)+
             "\",\"seq\":"+JsonNumber(p[0])+",\"line\":"+std::to_string(line)+"}";
    });
    return "{\"file\":\""+std::string(entry)+"\",\"observations\":["+out+
           "],\"omitted_observations\":"+std::to_string(omitted)+"}";
}
// Filter persisted crash records only; no scanning unrelated raw logs or
// dumps. Retain the report's evidence coordinates and do not infer CTD from
// missing END. Older schema-3 captures used the native log event.
inline std::string CrashSummary(const ArchiveReport& report,std::string_view entry)
{
    std::string out;
    unsigned count=0,omitted=0;
    EachReportRow(report.Bytes,[&](const auto& p,uint64_t line){
        std::string safe;
        if(p[3]=="native")safe=CrashEvidence(p[4]);
        else if(p[3]=="crash_evidence")
        {
            const auto kind=SpaceField(p[4],"kind");
            if(kind=="exception_handler_entered"||kind=="dump_may_have_failed"||
               kind=="dump_reported_created"||kind=="external_filter_invoked")safe="kind="+std::string(kind);
            else if(kind=="exception_observed")
            {
                const auto code=SpaceField(p[4],"code"),flags=SpaceField(p[4],"flags");
                // Reuse the same strict validation, without copying an address.
                safe=CrashEvidence("VectoredExceptionHandler: exception code is "+std::string(code)+
                                   ", at address omitted, flags "+std::string(flags));
            }
        }
        if(safe.empty())return;
        if(count>=64){++omitted;return;}
        if(count++)out+=",";
        out+="{\"seq\":"+JsonNumber(p[0])+",\"line\":"+std::to_string(line)+",\"evidence\":\""+safe+"\"}";
    });
    return "{\"file\":\""+std::string(entry)+"\",\"end_observed\":"+
        (report.Info.Ended?"true":"false")+",\"observations\":["+out+
        "],\"omitted_observations\":"+std::to_string(omitted)+"}";
}
struct ArchiveSource {std::string_view Entry;const ArchiveReport* Report;};
inline fs::path WriteArchive(const fs::path& root,const std::array<ArchiveSource,3>& sources,std::string_view scope)
{
    std::string metadata,missing,summaries,crashes;
    bool complete=true;
    const ArchiveReport* primary=nullptr;
    for(const auto& item:sources)
    {
        if(!item.Report)
        {
            if(!missing.empty())missing+=",";
            missing+="\""+std::string(item.Entry.substr(0,item.Entry.find('/')))+"\"";
            continue;
        }
        if(!primary)primary=item.Report;
        if(!metadata.empty()){metadata+=",";summaries+=",";crashes+=",";}
        metadata+=SourceJson(item.Report->Info,item.Entry);
        summaries+=NativeSummary(*item.Report,item.Entry);
        crashes+=CrashSummary(*item.Report,item.Entry);
        complete=complete&&item.Report->Info.Complete;
    }
    if(!primary)throw std::runtime_error("empty archive");
    const auto& info=primary->Info;
    const std::string manifest="{\"schema_version\":3,\"scope\":\""+std::string(scope)+"\",\"sources\":["+metadata+
        "],\"missing_sources\":["+missing+"],\"crash_evidence\":\"CrashEvidence.json\",\"crash_stack\":\"not_included\",\"raw_logs\":false,\"memory_dump\":false}";
    const std::string results="{\"schema_version\":3,\"status\":\""+std::string(complete?"NOT_VERIFIED":"INCOMPLETE")+
        "\",\"analysis_pending\":true,\"scope\":\""+std::string(scope)+"\",\"sources\":["+metadata+
        "],\"findings\":[],\"native_summaries\":["+summaries+
        "],\"note\":\"Native observations apply to individual events only; full analysis pending. Missing sources do not establish failure or success.\"}";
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
        zip.Add("CrashEvidence.json","{\"schema_version\":3,\"sources\":["+crashes+
            "],\"note\":\"Existing handler observations only. Missing END is an interrupted stream, not proof of CTD; no stack, raw log or dump included. Last queued events may be lost.\"}");
        zip.Add("MODEL-README.md",
            "# STM diagnostics (schema 3)\nSee Manifest.json for the actual source composition. "
            "Missing END, loss or malformed rows are incomplete. Read per-source sequence and recorded revision. "
            "Native summary is a bounded list of individual results and manual markers, not full game verification. "
            "Use the detailed schema-3 analyzer or inspect structured events. CrashEvidence.json contains only persisted handler observations; no stack/dump. "
            "Review report content (including notes and plugin names) before sharing.\n");
        for(const auto& item:sources)if(item.Report)zip.Add(std::string(item.Entry),item.Report->Bytes);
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
inline fs::path ExportLocalReport(const fs::path& root,std::string_view role,uint64_t exact,uint64_t excluded)
{
    const auto report=LoadLocalReport(root,role,exact,excluded);
    return WriteArchive(root,{{{"Client-A/Report.tsv",role=="client"?&report:nullptr},
                               {"Client-B/Report.tsv",nullptr},
                               {"Server/Report.tsv",role=="server"?&report:nullptr}}},"local_only");
}
// Explicit local server export: no peer file scan, no network transfer.
// Require a closed, matching server capture rather than copying a live file.
inline fs::path ExportWithLocalServer(const fs::path& root,uint64_t exact,uint64_t excluded)
{
    const auto client=LoadLocalReport(root,"client",exact,excluded);
    const auto link=ClientLink(client);
    if(!link.Server)throw std::runtime_error("server capture not identified");
    const auto server=LoadLocalReport(root,"server",link.Server);
    if(!server.Info.Complete||!LinkedServer(client,server))throw std::runtime_error("server not complete or not linked");
    return WriteArchive(root,{{{"Client-A/Report.tsv",&client},{"Client-B/Report.tsv",nullptr},
                               {"Server/Report.tsv",&server}}},"local_client_server");
}
// A future transport may supply the three independently authorized,
// validated buffers. Never invoke this from a packet receive/game thread.
inline fs::path ExportLinkedDuo(const fs::path& root,const ArchiveReport& a,const ArchiveReport& b,const ArchiveReport& server)
{
    if(!LinkedDuo(a,b,server))throw std::runtime_error("capture membership mismatch");
    return WriteArchive(root,{{{"Client-A/Report.tsv",&a},{"Client-B/Report.tsv",&b},
                               {"Server/Report.tsv",&server}}},"linked_duo");
}
// Previous server capture recovery is local only. Do not select any file
// written since this startup began, or repeat an already exported capture.
// A missing END remains a snapshot of an incomplete stream, not proof of CTD.
inline fs::path RecoverPreviousServer(const fs::path& root,fs::file_time_type before)
{
    const auto report=SelectLocalReport(root,"server",0,0,before);
    if(report.empty())return {};
    const auto id=DirectoryCapture(report.parent_path(),"server");
    if(!id)return {};
    const auto exports=root/"Exports";
    if(fs::is_directory(exports)&&SafeChild(root,exports,true))
    {
        const auto prefix="server-"+std::to_string(id)+"-";
        for(const auto& item:fs::directory_iterator(exports))
        {
            const auto name=item.path().filename().u8string();
            if(std::string(name.begin(),name.end()).starts_with(prefix)&&
               SafeChild(exports,item.path(),true)&&SafeChild(item.path(),item.path()/"STM-Diagnostics.zip",false))
                return {}; // earlier archive preserved, not revalidated or overwritten
        }
    }
    return ExportLocalReport(root,"server",id,0);
}
enum class ExportState { Idle, Working, Complete, Failed };
class ExportJob
{
    std::atomic<ExportState> Status{ExportState::Idle};
    std::mutex Mutex;
    std::filesystem::path Result;
    std::thread Worker;
public:
    ~ExportJob(){Wait();}
    void Wait() noexcept{if(Worker.joinable())Worker.join();}
    ExportState GetState()const noexcept{return Status.load();}
    fs::path Path()
    {std::lock_guard lock(Mutex);return Result;}
    // Called only by the local control thread. Worker owns filesystem work.
    bool Start(fs::path root,std::string role,uint64_t exact=0,uint64_t excluded=0,bool includeLocalServer=false,bool recoverServer=false,bool fallbackLocal=false) noexcept
    {
        if(GetState()==ExportState::Working)return false;
        try
        {
            if(Worker.joinable())Worker.join();
            {std::lock_guard lock(Mutex);Result.clear();}
            Status=ExportState::Working;
            const auto before=fs::file_time_type::clock::now();
            Worker=std::thread([this,root=std::move(root),role=std::move(role),exact,excluded,includeLocalServer,recoverServer,fallbackLocal,before]{
                try
                {
                    fs::path path;
                    if(recoverServer&&role=="server")path=RecoverPreviousServer(root,before);
                    else if(includeLocalServer&&role=="client")
                    {
                        try{path=ExportWithLocalServer(root,exact,excluded);}
                        catch(...){if(!fallbackLocal)throw;path=ExportLocalReport(root,role,exact,excluded);}
                    }
                    else path=ExportLocalReport(root,role,exact,excluded);
                    if(path.empty()){Status=ExportState::Idle;return;}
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
