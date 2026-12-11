// Minimal SKSE serialization ABI (PluginAPI.h, interface v4).
// No Skyrim structures, hooks or game-thread calls in this DLL.
#include <Windows.h>
#include <STMCoSaveFormat.h>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace
{
using namespace STMCoSave;
using U=uint32_t;
struct SKSEInterface
{
    U skseVersion,runtimeVersion,editorVersion,isEditor;
    void* (*QueryInterface)(U);
    U (*GetPluginHandle)();
};
struct Serialization
{
    using Callback=void(*)(Serialization*);
    U version;
    void (*SetUniqueID)(U,U);
    void (*SetRevertCallback)(U,Callback);
    void (*SetSaveCallback)(U,Callback);
    void (*SetLoadCallback)(U,Callback);
    void (*SetFormDeleteCallback)(U,void(*)(uint64_t));
    bool (*WriteRecord)(U,U,const void*,U);
    bool (*OpenRecord)(U,U);
    bool (*WriteRecordData)(const void*,U);
    bool (*GetNextRecordInfo)(U*,U*,U*);
    U (*ReadRecordData)(void*,U);
    bool (*ResolveHandle)(uint64_t,uint64_t*);
    bool (*ResolveFormId)(U,U*);
};
struct VersionData
{
    U dataVersion,pluginVersion;
    char name[256],author[256],supportEmail[252];
    U independenceEx,independence,compatibleVersions[16],seVersionRequired;
};
static_assert(sizeof(VersionData)==848);
constexpr U Runtime1170=(1u<<24)|(6u<<16)|(1170u<<4);
constexpr U Unique=0x534D5443,Record=0x504E4449,Version=1;
constexpr size_t MaxTotal=64u*1024u*1024u;
std::mutex mutex;
std::unordered_map<U,Bytes> pending;
std::unordered_map<U,DropBinding> drops;
constexpr U DropRecord=0x44524F50;
constexpr size_t MaxDrops=65536;
size_t total{};
// Volatile callback evidence, not saved state. Low bit is successful write;
// other bits identify the actual callback invocation.
uint64_t saveStamp{};
void Warn(const char* message) noexcept {OutputDebugStringA(message);}
bool Put(Bytes bytes)
{
    if(!Valid(bytes))return false;
    Header h{};size_t pos=0;Read(bytes,pos,h);
    auto it=pending.find(h.Form);
    const auto old=it==pending.end()?0u:it->second.size();
    if(total-old+bytes.size()>MaxTotal)return false;
    const auto size=bytes.size();
    pending.insert_or_assign(h.Form,std::move(bytes));total=total-old+size;
    return true;
}
bool PutDrop(const DropBinding& d)
{
    if(!ValidDrop(d)||(!drops.contains(d.Form)&&drops.size()>=MaxDrops))return false;
    if(const auto it=drops.find(d.Form);it!=drops.end()&&it->second.Token!=d.Token)return false;
    for(const auto& [form,old]:drops)
        if(form!=d.Form&&old.Token==d.Token)return false;
    drops.insert_or_assign(d.Form,d);return true;
}
void Revert(Serialization*) noexcept
{
    std::lock_guard lock(mutex);pending.clear();drops.clear();total=0;
}
// SKSE 2.2.8 catches exceptions from save callbacks itself. Do not mark
// this callback noexcept: a file write exception must not terminate Skyrim.
void Save(Serialization* s)
{
    std::lock_guard lock(mutex);
    saveStamp=(saveStamp&~uint64_t{1})+2;
    bool complete=true;
    for(const auto& [id,bytes]:pending)
        if(!s->WriteRecord(Record,Version,bytes.data(),static_cast<U>(bytes.size())))
        {complete=false;Warn("STMCoSave: pending inventory write failed\n");}
    for(const auto& [form,d]:drops)
        if(!s->WriteRecord(DropRecord,Version,&d,sizeof(d)))
        {complete=false;Warn("STMCoSave: drop binding write failed\n");}
    if(complete)saveStamp|=1;
}
void Load(Serialization* s) noexcept
{
    std::lock_guard lock(mutex);pending.clear();drops.clear();total=0;
    try
    {
        U type{},version{},length{};
        while(s->GetNextRecordInfo(&type,&version,&length))
        {
            if(type==DropRecord&&version==Version&&length==sizeof(DropBinding))
            {
                DropBinding d{};
                if(s->ReadRecordData(&d,sizeof(d))!=sizeof(d)||
                   !RemapDrop(d,[&](U in,U& out){return s->ResolveFormId(in,&out);})||
                   !PutDrop(d))Warn("STMCoSave: invalid drop binding skipped\n");
                continue;
            }
            if(type!=Record||version!=Version||length<sizeof(Header)||length>MaxRecord)
                continue;
            Bytes bytes(length);
            if(s->ReadRecordData(bytes.data(),length)!=length||
               !Remap(bytes,[&](U in,U& out){return s->ResolveFormId(in,&out);}))
            {Warn("STMCoSave: unreadable or unresolved pending inventory; native state unchanged\n");continue;}
            // A loaded ESS does not establish a current network generation.
            Header h{};size_t pos=0;Read(bytes,pos,h);h.Flags=(h.Flags|Restored)&~ExactCycle;Replace(bytes,0,h);
            if(pending.contains(h.Form)||!Put(std::move(bytes)))
                Warn("STMCoSave: duplicate or oversized pending record skipped\n");
        }
    }
    catch(...) {Warn("STMCoSave: pending inventory load interrupted\n");}
}
}
extern "C"
{
__declspec(dllexport) constinit VersionData SKSEPlugin_Version={
    1,1,"STMCoSave","STM","",1,0,{Runtime1170},0};
__declspec(dllexport) bool SKSEPlugin_Load(const SKSEInterface* skse)
{
    if(!skse||skse->isEditor||skse->runtimeVersion!=Runtime1170)return false;
    auto* s=static_cast<Serialization*>(skse->QueryInterface(3));
    if(!s||s->version<4)return false;
    const auto handle=skse->GetPluginHandle();
    if(handle==0xffffffffu)return false;
    s->SetUniqueID(handle,Unique);
    s->SetRevertCallback(handle,Revert);
    s->SetSaveCallback(handle,Save);
    s->SetLoadCallback(handle,Load);
    return true;
}
__declspec(dllexport) uint64_t STMCoSaveWriteStamp() noexcept
{
    std::lock_guard lock(mutex);return saveStamp;
}
__declspec(dllexport) bool STMCoSaveDropPut(const DropBinding* d) noexcept
{
    try {std::lock_guard lock(mutex);return d&&PutDrop(*d);} catch(...) {return false;}
}
__declspec(dllexport) bool STMCoSaveDropRead(U form,DropBinding* out) noexcept
{
    std::lock_guard lock(mutex);
    const auto it=drops.find(form);
    if(it==drops.end()||!out)return false;
    *out=it->second;return true;
}
__declspec(dllexport) bool STMCoSaveDropFind(uint64_t token,DropBinding* out) noexcept
{
    std::lock_guard lock(mutex);
    if(!out)return false;
    for(const auto& [form,d]:drops)if(d.Token==token){*out=d;return true;}
    return false;
}
__declspec(dllexport) bool STMCoSaveDropSeen(uint64_t token) noexcept
{
    std::lock_guard lock(mutex);
    for(const auto& [form,d]:drops)if(d.Token==token)return true;
    return false;
}
__declspec(dllexport) void STMCoSaveDropErase(U form,uint64_t token) noexcept
{
    std::lock_guard lock(mutex);
    if(auto it=drops.find(form);it!=drops.end()&&it->second.Token==token)drops.erase(it);
}
__declspec(dllexport) U STMCoSaveDropList(U cell,DropBinding* out,U capacity) noexcept
{
    std::lock_guard lock(mutex);
    U count{};
    for(const auto& [form,d]:drops)
        if(d.Cell==cell){if(out&&count<capacity)out[count]=d;++count;}
    return count;
}
__declspec(dllexport) bool STMCoSavePut(const void* data,U length) noexcept
{
    try
    {
        if(!data||length<sizeof(Header)||length>MaxRecord)return false;
        const auto* p=static_cast<const uint8_t*>(data);
        Bytes bytes(p,p+length);std::lock_guard lock(mutex);return Put(std::move(bytes));
    }
    catch(...) {return false;}
}
__declspec(dllexport) void STMCoSaveDetach() noexcept
{
    std::lock_guard lock(mutex);
    for(auto& [id,bytes]:pending)
    {
        Header h{};size_t pos=0;Read(bytes,pos,h);h.Flags=(h.Flags|Restored)&~ExactCycle;Replace(bytes,0,h);
    }
}
__declspec(dllexport) bool STMCoSaveAny() noexcept
{
    std::lock_guard lock(mutex);return !pending.empty();
}
// Put and Load validate the entire record before publication. Flags
// are changed only under this same lock. No payload copy or revalidation
// is needed to inspect this already validated header.
__declspec(dllexport) U STMCoSaveFlags(U form) noexcept
{
    std::lock_guard lock(mutex);
    const auto it=pending.find(form);
    if(it==pending.end())return 0;
    Header h{};size_t pos=0;
    return Read(it->second,pos,h)?h.Flags:0;
}
__declspec(dllexport) U STMCoSaveRead(U form,void* data,U capacity) noexcept
{
    std::lock_guard lock(mutex);
    const auto it=pending.find(form);
    if(it==pending.end())return 0;
    const auto size=static_cast<U>(it->second.size());
    if(!data)return size;
    if(capacity<size)return 0;
    std::memcpy(data,it->second.data(),size);return size;
}
__declspec(dllexport) void STMCoSaveErase(U form) noexcept
{
    std::lock_guard lock(mutex);
    if(const auto it=pending.find(form);it!=pending.end())
    {total-=it->second.size();pending.erase(it);}
}
__declspec(dllexport) void STMCoSaveConflict(U form) noexcept
{
    std::lock_guard lock(mutex);
    if(const auto it=pending.find(form);it!=pending.end())
    {
        Header h{};size_t pos=0;Read(it->second,pos,h);h.Flags=AfterLocalMutation(h.Flags,false);Replace(it->second,0,h);
    }
}
__declspec(dllexport) void STMCoSaveLocalAddition(U form) noexcept
{
    std::lock_guard lock(mutex);
    if(const auto it=pending.find(form);it!=pending.end())
    {
        Header h{};size_t pos=0;Read(it->second,pos,h);h.Flags=AfterLocalMutation(h.Flags,true);Replace(it->second,0,h);
    }
}
__declspec(dllexport) void STMCoSaveLocalWithdrawal(U form,U base) noexcept
{
    std::lock_guard lock(mutex);
    if(const auto it=pending.find(form);it!=pending.end())
    {
        Header h{};size_t pos=0;Read(it->second,pos,h);
        if(h.Flags&Conflict)return; // already disputed; do not clear earlier evidence
        h.Flags=AfterLocalMutation(h.Flags,PendingExcludesBase(it->second,base));
        Replace(it->second,0,h);
    }
}
}
