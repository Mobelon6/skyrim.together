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
size_t total{};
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
void Revert(Serialization*) noexcept
{
    std::lock_guard lock(mutex);pending.clear();total=0;
}
void Save(Serialization* s) noexcept
{
    std::lock_guard lock(mutex);
    for(const auto& [id,bytes]:pending)
        if(!s->WriteRecord(Record,Version,bytes.data(),static_cast<U>(bytes.size())))
            Warn("STMCoSave: pending inventory write failed\n");
}
void Load(Serialization* s) noexcept
{
    std::lock_guard lock(mutex);pending.clear();total=0;
    try
    {
        U type{},version{},length{};
        while(s->GetNextRecordInfo(&type,&version,&length))
        {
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
        Header h{};size_t pos=0;Read(bytes,pos,h);h.Flags|=Restored;Replace(bytes,0,h);
    }
}
__declspec(dllexport) bool STMCoSaveAny() noexcept
{
    std::lock_guard lock(mutex);return !pending.empty();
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
        Header h{};size_t pos=0;Read(it->second,pos,h);h.Flags=(h.Flags|Conflict)&~ExactCycle;Replace(it->second,0,h);
    }
}
}
