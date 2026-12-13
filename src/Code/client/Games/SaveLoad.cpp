#include <TiltedOnlinePCH.h>
#include <cstring>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>

#include <SaveLoad.h>
#include <Games/Overrides.h>

#include <Forms/TESForm.h>

#include <World.h>
#include <VersionDb.h>
#include <Games/NativeSave.h>
#include <Services/PairedSaveClient.h>
#include <Utils.h>
#include <SavePool.h>
#include <ScriptExtender.h>
#include <base/simpleini/SimpleIni.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <unordered_set>
#include <algorithm>
#include <PlayerCharacter.h>
#include <Forms/TESNPC.h>
#include <Forms/TESObjectCELL.h>
#include <Interface/UI.h>
#include <AI/Movement/PlayerControls.h>
#include <array>
#include <atomic>
#include <memory>
#include <chrono>
#include <functional>
#include <charconv>
#include <ctime>

#include <TiltedCore/Serialization.hpp>
#include <TiltedCore/Buffer.hpp>

using TiltedPhoques::Serialization;
using TiltedPhoques::ViewBuffer;

BGSSaveFormBuffer::BGSSaveFormBuffer()
{
    TP_THIS_FUNCTION(CtorT, BGSSaveFormBuffer*, BGSSaveFormBuffer);

    POINTER_SKYRIMSE(CtorT, ctor, 36035);

    TiltedPhoques::ThisCall(ctor, this);

    position = 0;
}

void BGSSaveFormBuffer::WriteId(uint32_t aId) noexcept
{
    uint32_t modId = 0;
    uint32_t baseId = 0;

    World::Get().GetModSystem().GetServerModId(aId, modId, baseId);

    auto pWriteLocation = reinterpret_cast<uint8_t*>(buffer + position);

    ViewBuffer view(pWriteLocation, capacity - position);
    Buffer::Writer writer(&view);

    Serialization::WriteVarInt(writer, modId);
    Serialization::WriteVarInt(writer, baseId);

    position += writer.Size() & 0xFFFFFFFF;
}

BGSLoadFormBuffer::BGSLoadFormBuffer(const uint32_t aChangeFlags)
{
    TP_THIS_FUNCTION(CtorT, BGSLoadFormBuffer*, BGSLoadFormBuffer);

    POINTER_SKYRIMSE(CtorT, ctor, 35993);

    TiltedPhoques::ThisCall(ctor, this);

    changeFlags = aChangeFlags;
    loadFlag = 0x40;
    position = 0;
    maybeMoreFlags = 0;

    unk1C = -1;
}

TP_THIS_FUNCTION(TBGSLoadFormBuffer_ReadFormId, bool, BGSLoadFormBuffer, uint32_t&);
TP_THIS_FUNCTION(TBGSSaveFormBuffer_WriteFormId, void, BGSSaveFormBuffer, TESForm*);
TP_THIS_FUNCTION(TBGSSaveFormBuffer_WriteId, void, BGSSaveFormBuffer, uint64_t);

static TBGSSaveFormBuffer_WriteFormId* RealBGSSaveFormBuffer_WriteFormId = nullptr;
static TBGSLoadFormBuffer_ReadFormId* RealBGSLoadFormBuffer_ReadFormId = nullptr;
static TBGSSaveFormBuffer_WriteId* RealBGSSaveFormBuffer_WriteId = nullptr;

void TP_MAKE_THISCALL(BGSSaveFormBuffer_WriteFormId, BGSSaveFormBuffer, TESForm* apForm)
{
    if (!ScopedSaveLoadOverride::IsOverriden())
    {
        TiltedPhoques::ThisCall(RealBGSSaveFormBuffer_WriteFormId, apThis, apForm);
        return;
    }

    apThis->WriteId(apForm ? apForm->formID : 0);
}

void TP_MAKE_THISCALL(BGSSaveFormBuffer_WriteId, BGSSaveFormBuffer, uint64_t aId)
{
    if (!ScopedSaveLoadOverride::IsOverriden())
    {
        TiltedPhoques::ThisCall(RealBGSSaveFormBuffer_WriteId, apThis, aId);
        return;
    }

    apThis->WriteId(aId & 0xFFFFFFFF);
}

bool TP_MAKE_THISCALL(BGSLoadFormBuffer_LoadFormId, BGSLoadFormBuffer, uint32_t& aFormId)
{
    if (!ScopedSaveLoadOverride::IsOverriden())
    {
        return TiltedPhoques::ThisCall(RealBGSLoadFormBuffer_ReadFormId, apThis, aFormId);
    }

    uint8_t* pReadLocation = (uint8_t*)(apThis->buffer + apThis->position);

    ViewBuffer buffer(pReadLocation, apThis->capacity - apThis->position);
    ViewBuffer::Reader reader(&buffer);

    const uint32_t modId = Serialization::ReadVarInt(reader) & 0xFFFFFFFF;
    const uint32_t baseId = Serialization::ReadVarInt(reader) & 0xFFFFFFFF;

    aFormId = 0;

    if (modId != 0 || baseId != 0)
    {
        aFormId = World::Get().GetModSystem().GetGameId(modId, baseId);
        if (aFormId == 0)
            spdlog::warn("Failed to resolve form {:X}:{:X} while loading form {:X}", modId, baseId, apThis->formId);
    }

    apThis->position += reader.Size() & 0xFFFFFFFF;

    return true;
}

static TiltedPhoques::Initializer s_saveLoadHooks(
    []()
    {
        POINTER_SKYRIMSE(TBGSLoadFormBuffer_ReadFormId, s_readFormId, 36000);
        POINTER_SKYRIMSE(TBGSSaveFormBuffer_WriteFormId, s_writeFormId, 36048);
        POINTER_SKYRIMSE(TBGSSaveFormBuffer_WriteId, s_writeId, 36047);

        RealBGSLoadFormBuffer_ReadFormId = s_readFormId.Get();
        RealBGSSaveFormBuffer_WriteFormId = s_writeFormId.Get();
        RealBGSSaveFormBuffer_WriteId = s_writeId.Get();

        TP_HOOK(&RealBGSLoadFormBuffer_ReadFormId, BGSLoadFormBuffer_LoadFormId);
        TP_HOOK(&RealBGSSaveFormBuffer_WriteFormId, BGSSaveFormBuffer_WriteFormId);
        TP_HOOK(&RealBGSSaveFormBuffer_WriteId, BGSSaveFormBuffer_WriteId);
    });

namespace
{
// Steam 1.6.1170: same native loader addresses verified in the donor against
// SKSE 2.2.8 and Address Library AE ID 35728. No campaign checkpoint hooks.
using LoadRequest=bool(BGSSaveLoadManager*,const char*,int32_t,uint32_t,uint32_t);
using LoadWorld=bool(BGSSaveLoadManager*,uint64_t*,uint32_t,uint32_t,void*);
LoadRequest* realLoadRequest{};
LoadWorld* realLoadWorld{};

template <class Fn,class... Args>
bool WithLoadBoundary(Fn* original,Args... args)
{
    World* world=World::Exists()?&World::Get():nullptr;
    if (world) world->BeginSaveLoad();
    struct Scope { World* Instance; ~Scope(){if (Instance) Instance->EndSaveLoad();} } scope{world};
    RuntimeDiagnostics::RecordLazy("native_load_begin",[]{return "requested=true";});
    const bool result=original(args...); // always preserve the native result
    RuntimeDiagnostics::RecordLazy("native_load_return",[&]{return fmt::format("accepted={}",result);});
    return result;
}

bool HookLoadRequest(BGSSaveLoadManager* manager,const char* name,int32_t device,uint32_t stats,uint32_t check)
{
    return WithLoadBoundary(realLoadRequest,manager,name,device,stats,check);
}
bool HookLoadWorld(BGSSaveLoadManager* manager,uint64_t* data,uint32_t flags,uint32_t mode,void* context)
{
    return WithLoadBoundary(realLoadWorld,manager,data,flags,mode,context);
}
bool ExecutableAddress(const void* address)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!address || !VirtualQuery(address,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
        (info.Protect & (PAGE_GUARD|PAGE_NOACCESS))) return false;
    const auto protection=info.Protect & 0xff;
    return protection==PAGE_EXECUTE || protection==PAGE_EXECUTE_READ ||
        protection==PAGE_EXECUTE_READWRITE || protection==PAGE_EXECUTE_WRITECOPY;
}
// The native Save_Internal function is also used by SKSE's Game.SaveGame.
using SaveRequest=bool(BGSSaveLoadManager*,int32_t,uint32_t,const char*);
SaveRequest* realSaveRequest{};
std::atomic<unsigned> nativeSaveDepth{};
// AE 1.6.1170: the regular-save command used by Engine Fixes goes
// through 613671 -> 613784 -> Save_Internal(5,0,nullptr) at 6137D5.
// Preserve that type and supply only the pool filename. Never run
// serialization from input, VM update, or network callbacks.
struct PendingSave
{
    enum Phase { Waiting, Writing, Accepted, Failed };
    std::atomic<Phase> State{Waiting};
    std::string Name;
    uint64_t Ticket{};
    std::chrono::steady_clock::time_point Deadline{};
    uint64_t (*Stamp)(){};
    uint64_t Before{},After{};
    std::function<void(bool)> Finish;
    std::function<bool()> Visible;
    std::chrono::steady_clock::time_point CheckUntil{},NextCheck{};
};
std::atomic<std::shared_ptr<PendingSave>> pendingSave{};
bool CurrentSave(const PendingSave& save) noexcept
{
    return World::Exists()&&!World::Get().IsWorldResetPending()&&
        World::Get().GetRunner().AllowsWorldTicket(save.Ticket);
}
bool ObserveSave(BGSSaveLoadManager* manager,int32_t device,uint32_t stats,const char* name)
{
    nativeSaveDepth.fetch_add(1,std::memory_order_acq_rel);
    struct Guard{~Guard(){nativeSaveDepth.fetch_sub(1,std::memory_order_acq_rel);}} guard;
    std::shared_ptr<PendingSave> request;
    if(device==5&&!stats&&!name&&nativeSaveDepth.load()==1)
    {
        auto candidate=pendingSave.load();
        auto expected=PendingSave::Waiting;
        if(candidate&&CurrentSave(*candidate)&&std::chrono::steady_clock::now()<candidate->Deadline&&
           candidate->State.compare_exchange_strong(expected,PendingSave::Writing))
            request=std::move(candidate);
    }
    if(request)spdlog::info("STM save: native write entered");
    if(request&&request->Stamp)request->Before=request->Stamp();
    const bool result=realSaveRequest(manager,device,stats,request?request->Name.c_str():name);
    if(request)spdlog::info("STM save: native write returned");
    if(request&&request->Stamp)request->After=request->Stamp();
    if(request)request->State.store(result?PendingSave::Accepted:PendingSave::Failed);
    RuntimeDiagnostics::RecordLazy("native_save_return",[&]{return fmt::format("accepted={}",result);});
    return result;
}

BGSSaveLoadManager* SaveManager() noexcept
{
    if(!realSaveRequest)return nullptr;
    auto* base=reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    if(!base)return nullptr;
    // SKSE 2.2.8 GameData.cpp: g_saveLoadManager, 1.6.1170.
    return *reinterpret_cast<BGSSaveLoadManager**>(base+0x0317ABF0);
}

std::filesystem::path NativeSavePath(const std::string& filename)
{
    // AE 1.6.1170: Save_Internal calls this singleton. The constructor
    // installs BSWin32SaveDataSystemUtility, whose slot 2 adds .ess once.
    auto* base=reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    if(!base||!realSaveRequest)return {};
    using GetUtility=void*();
    using PreparePath=int(void*,const char*,char*,bool,bool);
    auto* get=reinterpret_cast<GetUtility*>(base+0x152E130);
    if(!ExecutableAddress(base+0x152E130))return {};
    auto* utility=get();
    if(!utility)return {};
    auto** table=*reinterpret_cast<void***>(utility);
    if(table!=reinterpret_cast<void**>(base+0x1AC8CB8)||
        table[2]!=base+0x15302A0||!ExecutableAddress(table[2]))return {};
    std::array<char,MAX_PATH> buffer{};
    if(reinterpret_cast<PreparePath*>(table[2])(utility,filename.c_str(),buffer.data(),false,false)||buffer.back()!=0)return {};
    std::filesystem::path path(buffer.data());
    if(!path.is_absolute()||_stricmp(path.filename().string().c_str(),filename.c_str()))return {};
    return path;
}

std::string HexName(const char* name)
{
    if(!name||!*name)return {};
    std::string result;constexpr char hex[]="0123456789ABCDEF";
    for(auto* c=reinterpret_cast<const unsigned char*>(name);*c;++c)
    {
        if(result.size()>=160)return {};
        result+=hex[*c>>4];result+=hex[*c&15];
    }
    return result;
}

std::string SaveOwner(BGSSaveLoadManager* manager,PlayerCharacter* player)
{
    if(!manager||!player)return {};
    uint64_t id{};std::memcpy(&id,reinterpret_cast<const uint8_t*>(manager)+0xD0,sizeof(id));
    auto* base=Cast<TESNPC>(player->baseForm);
    const auto hex=base?HexName(base->fullName.value.AsAscii()):std::string{};
    if(!id||hex.empty())return {};
    return fmt::format("{:08X}_{:X}_{}",static_cast<uint32_t>(id),static_cast<uint32_t>(id>>32),hex);
}
struct WrittenSave
{
    uint64_t Token{};
    std::filesystem::path Ess;
    std::string Owner;
};
WrittenSave lastPeriodic,lastQuick; // volatile evidence, cleared on world replacement
WrittenSave& Evidence(SavePool::Kind kind)
{return kind==SavePool::Kind::Periodic?lastPeriodic:lastQuick;}
bool OrdinaryFile(const std::filesystem::path& path)
{
    // Do not follow links or operate on a directory. MO2's effective native
    // path is used; there is no separate profile-directory guessing.
    const auto attrs=GetFileAttributesW(path.c_str());
    return attrs!=INVALID_FILE_ATTRIBUTES&&!(attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
        std::filesystem::is_regular_file(std::filesystem::symlink_status(path))&&std::filesystem::file_size(path)>0;
}
std::filesystem::path Companion(std::filesystem::path path)
{path.replace_extension(".skse");return path;}
// Game-thread only. A failed adapter callback can leave two nonempty
// files. Keep this evidence across world changes, scoped to the full path.
std::unordered_set<std::filesystem::path> rejectedNamedSaves;
std::filesystem::path FailureMarker(std::filesystem::path ess)
{
    ess+=".stm-incomplete";
    return ess;
}
bool HasFailureMarker(const std::filesystem::path& ess)
{
    // An inaccessible marker is not evidence that the slot is safe.
    return std::filesystem::symlink_status(FailureMarker(ess)).type()!=std::filesystem::file_type::not_found;
}
bool MarkFailedWrite(const std::filesystem::path& ess)
{
    const auto marker=FailureMarker(ess);
    auto file=CreateFileW(marker.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    CloseHandle(file);
    return true;
}
bool CompleteFiles(const std::filesystem::path& ess)
{
    if(!OrdinaryFile(ess))return false;
    const auto companion=Companion(ess);
    // SKSE normally produces its co-save; do not report a complete write or
    // replace an old save if the expected companion is absent/unreadable.
    if(IsScriptExtenderLoaded()||std::filesystem::exists(companion))return OrdinaryFile(companion);
    return true;
}
bool ConfirmedFiles(const std::filesystem::path& ess)
{
    return !rejectedNamedSaves.count(ess)&&CompleteFiles(ess)&&!HasFailureMarker(ess);
}
uint32_t PoolLimit(SavePool::Kind kind)
{
    const bool quick=kind==SavePool::Kind::Quick;
    const uint32_t fallback=quick?5u:3u;
    wchar_t path[32768]{};
    const auto count=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    if(!count||count>=std::size(path))return fallback;
    const auto file=std::filesystem::path(path).parent_path()/L"Data"/L"MCM"/L"Settings"/L"SkyrimTogether.ini";
    std::ifstream in(file,std::ios::binary);
    if(!in)return fallback;
    in.seekg(0,std::ios::end);const auto length=in.tellg();
    if(length<0||length>65536)return fallback;
    in.seekg(0);std::string contents(static_cast<size_t>(length),'\0');
    if(!contents.empty()&&!in.read(contents.data(),static_cast<std::streamsize>(contents.size())))return fallback;
    CSimpleIni settings;
    if(settings.LoadData(contents.c_str())<0)return fallback;
    const auto limit=settings.GetLongValue("Saves",quick?"iQuickSlots":"iPeriodicSlots",fallback);
    return limit>=(quick?0:1)&&limit<=20?static_cast<uint32_t>(limit):fallback;
}

// Load readiness is intentionally distinct from save readiness. Combat,
// disabled movement and death must not turn a named F9 into a save gate.
// AE 1.6.1170 QuickSaveLoadHandler::ProcessButton checks UI +0x160
// and calls the load predicate at RVA 610860 before queuing F9.
// QuickSaveLoadHandler checks the pause count then calls this with true.
using CanQuickSave=bool(BGSSaveLoadManager*,bool);
CanQuickSave* canQuickSave{};
bool SaveReady(bool paired) noexcept;
bool WriteNamed(uint64_t token,SavePool::Kind kind,bool paired=true) noexcept;
using CanQuickLoad=bool(BGSSaveLoadManager*);
CanQuickLoad* canQuickLoad{};
bool QuickLoadReady() noexcept
{
    if(!realLoadRequest||!World::Exists()||!SaveManager()||
        nativeSaveDepth.load(std::memory_order_acquire))return false;
    auto& world=World::Get();
    auto* ui=UI::Get();
    return world.IsSaveFrame()&&!world.IsLoadingSave()&&!world.GetTransport().AtTitle()&&
        PlayerCharacter::Get()&&ui&&!ui->numPausesGame&&!world.GetOverlayService().GetActive()&&
        !ui->GetMenuOpen(BSFixedString("Main Menu"))&&!ui->GetMenuOpen(BSFixedString("Loading Menu"))&&
        canQuickLoad&&canQuickLoad(SaveManager());
}
bool RequestLatestQuickLoad()
{
    if(!QuickLoadReady()||!PoolLimit(SavePool::Kind::Quick))return false;
    const auto owner=SaveOwner(SaveManager(),PlayerCharacter::Get());
    const auto probe=NativeSavePath("STMPathProbe.ess");
    if(owner.empty()||probe.empty())return false;
    SavePool::LatestQuick latest;
    std::filesystem::path selected;
    for(const auto& item:std::filesystem::directory_iterator(probe.parent_path()))
    {
        const auto& path=item.path();
        if(_stricmp(path.extension().string().c_str(),".ess"))continue;
        const auto entry=SavePool::Parse(path.stem().string(),owner,SavePool::Kind::Quick);
        if(!entry||NativeSavePath(path.filename().string())!=path||!ConfirmedFiles(path))continue;
        if(latest.Consider(*entry))selected=path;
    }
    if(!latest.Ready()||selected.empty())return false;
    RuntimeDiagnostics::RecordLazy("quickload_selected",[&]{return fmt::format("save_number={}",latest.Number);});
    // Do not load synchronously from inside the input handler. The existing
    // world runner invalidates stale requests at world/session boundaries.
    World::Get().GetRunner().Queue([owner,selected]{
        try
        {
            if(QuickLoadReady()&&PoolLimit(SavePool::Kind::Quick)&&
                SaveOwner(SaveManager(),PlayerCharacter::Get())==owner&&
                NativeSavePath(selected.filename().string())==selected&&ConfirmedFiles(selected))
            {
                const auto name=selected.stem().string();
                // Exact native SKSE 2.2.8 Load_Internal arguments; retain
                // our existing load boundary and SKSE's pre/post call sites.
                // A failed native attempt is not permission to load another ESS.
                if(HookLoadRequest(SaveManager(),name.c_str(),-1,0,1))return;
            }
        }
        catch(...) {}
        Utils::ShowHudMessage("Не удалось загрузить быстрое сохранение. Выберите сохранение в меню или повторите F9.");
    });
    return true;
}

// Skyrim AE QuickSaveLoadHandler::ProcessButton, vtable slot 5 (215789).
// Read only the documented ButtonEvent prefix and the mapped action.
struct SaveButton
{
    uint8_t pad[0x18];
    const char* UserEvent;
    uint32_t Code,Pad;
    float Value,Held;
};
static_assert(offsetof(SaveButton,UserEvent)==0x18&&offsetof(SaveButton,Value)==0x28&&sizeof(SaveButton)==0x30);
using QuickButtonHandler=bool(void*,const SaveButton*);
QuickButtonHandler* originalQuickButton{};
using QueueNativeQuick=void(BGSSaveLoadManager*,uint32_t);
QueueNativeQuick* queueNativeQuick{};
bool QueueNamed(const std::string& name,uint64_t (*stamp)(),std::function<void(bool,bool)> finish,std::function<bool()> visible=nullptr)
{
    if(!queueNativeQuick)return false;
    auto& runner=World::Get().GetRunner();
    auto request=std::make_shared<PendingSave>();
    request->Ticket=runner.WorldTicket();
    if(!CurrentSave(*request))return false;
    request->Name=name;
    request->Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    request->Stamp=stamp;
    request->Visible=std::move(visible);
    request->Finish=[raw=request.get(),finish=std::move(finish)](bool ok){
        finish(ok,!raw->Stamp||(raw->After!=raw->Before&&(raw->After&1u)!=0));
    };
    std::shared_ptr<PendingSave> empty;
    if(!pendingSave.compare_exchange_strong(empty,request))return false;
    RuntimeDiagnostics::RecordLazy("named_save_queued",[]{return "native_quick";});
    spdlog::info("STM save: dispatching native request");
    queueNativeQuick(SaveManager(),0xF0000080u);
    spdlog::info("STM save: awaiting native pump");
    return true;
}
void FinishLocalQuick(uint64_t token,uint32_t slot)
{
    const bool pairReady=NativeSave::Ready();
    if(!pairReady||!PairedSaveClient::RequestQuick(token))
    {
        World::Get().GetRunner().Queue([token]{NativeSave::RotateQuick(token);});
        const auto& settings=World::Get().GetServerSettings();
        if(settings.PairQuickSaves && settings.QuickSavePeer && !settings.CanStartPairedQuick)
            Utils::ShowHudMessage(settings.QuickSaveChoice==2?
                "Игра сохранена локально. Совместное F5 запускает напарник.":
                "Игра сохранена локально. Проверьте инициатора F5 в MCM.");
        else if(settings.PairQuickSaves && settings.QuickSavePeer)
            Utils::ShowHudMessage("Игра сохранена локально. Совместное сохранение не начато.");
        else if(!settings.PairQuickSaves && settings.QuickSavePeer)
            Utils::ShowHudMessage("Игра сохранена локально. Совместное F5 выключено на сервере.");
        else Utils::ShowHudMessage(fmt::format("Быстрое сохранение №{} создано.",slot).c_str());
    }
}
bool TryPoolCommand(bool load)
{
    if(load)
    {
        try{return RequestLatestQuickLoad();}
        catch(...){return false;}
    }
    else
    {
        if(pendingSave.load())return true; // coalesce key repeat until completion
        spdlog::info("STM save: F5 admission");
        const bool ready=SaveReady(false);
        RuntimeDiagnostics::RecordLazy("quick_button",[&]{
            const auto* settings=World::Exists()?&World::Get().GetServerSettings():nullptr;
            return fmt::format("ready={} enabled={} allowed={} peer={}",ready,settings&&settings->PairQuickSaves,
                settings&&settings->CanStartPairedQuick,settings?settings->QuickSavePeer:0);});
        if (!ready) return false;
        try
        {
            if(!PoolLimit(SavePool::Kind::Quick))
                RuntimeDiagnostics::RecordLazy("quick_local_only",[]{return "reason=pool_disabled";});
            else
            {
                const auto token=PairedSaveClient::NextQuickToken();
                return WriteNamed(token,SavePool::Kind::Quick,false);
            }
        }
        catch(...) {} // failure never disables the ordinary quicksave
    }
    return false;
}
bool HookQuickButton(void* handler,const SaveButton* event)
{
    if(!event||!event->UserEvent||!(event->Value>0.f)||event->Held!=0.f||!World::Exists())
        return originalQuickButton(handler,event);
    const bool load=!_stricmp(event->UserEvent,"Quickload");
    if(!load&&_stricmp(event->UserEvent,"Quicksave"))return originalQuickButton(handler,event);
    auto& world=World::Get();
    if(world.IsSaveFrame())return TryPoolCommand(load)||originalQuickButton(handler,event);

    auto& runner=world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if(!queueNativeQuick||!(load?canQuickLoad!=nullptr:canQuickSave!=nullptr)||
       !runner.AllowsWorldTicket(ticket)||world.IsLoadingSave()||world.GetTransport().AtTitle())
        return originalQuickButton(handler,event);
    // Input event and handler are borrowed. Only carry the action into this world.
    RuntimeDiagnostics::RecordLazy("quick_deferred",[load]{return load?"F9":"F5";});
    runner.Queue([load,ticket]{
        auto& current=World::Get();
        if(!current.GetRunner().AllowsWorldTicket(ticket)||!current.IsSaveFrame()||
           current.IsLoadingSave()||current.GetTransport().AtTitle()||nativeSaveDepth)return;
        if(TryPoolCommand(load))return;
        auto* manager=SaveManager();
        auto* ui=UI::Get();
        if(manager&&ui&&!ui->numPausesGame&&!nativeSaveDepth&&current.GetRunner().AllowsWorldTicket(ticket)&&
           (load?canQuickLoad(manager):canQuickSave(manager,true)))
            queueNativeQuick(manager,load?0xD0000400u:0xF0000200u);
    });
    return true;
}
void InstallQuickButton(VersionDb& db)
{
    auto* base=reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    if(!base||db.GetLoadedVersionString()!="1.6.1170.0")return;
    auto** table=reinterpret_cast<void**>(base+0x18FD710);
    if(table[5]!=base+0x94AA60||!ExecutableAddress(table[5]))return;
    DWORD protection{};
    if(!VirtualProtect(&table[5],sizeof(void*),PAGE_READWRITE,&protection))return;
    originalQuickButton=reinterpret_cast<QuickButtonHandler*>(table[5]);
    table[5]=reinterpret_cast<void*>(&HookQuickButton);
    DWORD ignored{};VirtualProtect(&table[5],sizeof(void*),protection,&ignored);
}

TiltedPhoques::Initializer s_worldLoadHooks([]()
{
    auto& db=VersionDb::Get();
    if (db.GetLoadedVersionString()!="1.6.1170.0") return;
    unsigned long long offset{};
    if (!db.FindOffsetById(35728,offset) || offset!=0x610480)
    {
        spdlog::warn("STM early load hook unavailable; using native load event");
        return;
    }
    auto* base=reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    if (!base) return;
    auto* request=db.FindAddressById(35728);
    auto* load=base+0x605F90;
    if (request!=base+offset || !ExecutableAddress(request) || !ExecutableAddress(load)) return;
    realLoadRequest=reinterpret_cast<LoadRequest*>(request);
    realLoadWorld=reinterpret_cast<LoadWorld*>(load);
    TP_HOOK(&realLoadRequest,HookLoadRequest);
    TP_HOOK(&realLoadWorld,HookLoadWorld);
    unsigned long long saveOffset{};
    if(!db.FindOffsetById(35727,saveOffset)||saveOffset!=0x60FD40)return;
    auto* save=db.FindAddressById(35727);
    if(save!=base+saveOffset||!ExecutableAddress(save))return;
    realSaveRequest=reinterpret_cast<SaveRequest*>(save);
    TP_HOOK(&realSaveRequest,ObserveSave);
    if(ExecutableAddress(base+0x610740))canQuickSave=reinterpret_cast<CanQuickSave*>(base+0x610740);
    auto* predicate=base+0x610860;
    if(ExecutableAddress(predicate))canQuickLoad=reinterpret_cast<CanQuickLoad*>(predicate);
    // AE 1.6.1170 QuickSaveLoadHandler common dispatch after both predicates.
    const auto* call=base+0x94AB06;
    int32_t displacement{};
    std::memcpy(&displacement,call+1,sizeof(displacement));
    if(*call==0xE8&&displacement==0x612D70-0x94AB0B&&ExecutableAddress(base+0x612D70))
        queueNativeQuick=reinterpret_cast<QueueNativeQuick*>(base+0x612D70);
    InstallQuickButton(db);
});
}

namespace
{
bool SaveReady(bool paired) noexcept
{
    const auto blocked=[](const char* reason){
        RuntimeDiagnostics::RecordLazy("save_not_ready",[&]{return fmt::format("reason={}",reason);});
        return false;
    };
    if(!World::Exists()||!SaveManager()||nativeSaveDepth.load(std::memory_order_acquire))return blocked("manager_or_saving");
    auto& world=World::Get();
    if(!world.IsSaveFrame())return blocked("not_game_thread");
    if(world.IsLoadingSave())return blocked("loading");
    if(world.GetTransport().AtTitle())return blocked("title");
    auto* p=PlayerCharacter::Get();auto* ui=UI::Get();
    if(!p||!ui||!p->GetNiNode()||!p->GetParentCellEx()||!p->GetParentCellEx()->IsAttached())return blocked("player_or_cell");
    if(p->IsDead()||p->actorState.IsBleedingOut())return blocked("life");
    if(paired&&p->IsInCombat())return blocked("combat");
    if(ui->numPausesGame||ui->IsUnpausedMenuOpen())return blocked("pause_or_menu");
    if(paired&&ui->numDisablePauseMenu)return blocked("pause_disabled");
    if(world.GetOverlayService().GetActive())return blocked("overlay");
    if(paired&&!BSInputEnableManager::IsMovementControlsEnabled())return blocked("movement_disabled");
    for(const char* menu:{"Main Menu","Loading Menu","Dialogue Menu","Journal Menu","Sleep/Wait Menu",
        "MapMenu","ContainerMenu","BarterMenu","Crafting Menu","RaceSex Menu","Lockpicking Menu"})
        if(ui->GetMenuOpen(BSFixedString(menu)))return blocked(menu);
    if(!canQuickSave||!canQuickSave(SaveManager(),true))return blocked("native");
    return true;
}

bool WriteNamed(uint64_t token,SavePool::Kind kind,bool paired) noexcept
{
    const auto fail=[&](const char* reason){
        RuntimeDiagnostics::RecordLazy("named_save_skipped",[&]{return fmt::format("token={} reason={}",token,reason);});
        return false;
    };
    spdlog::info("STM save: preparing named slot");
    auto& evidence=Evidence(kind);evidence={};
    if(!token||!SaveReady(paired))return false;
    try
    {
        auto* manager=SaveManager();auto* player=PlayerCharacter::Get();
        if(!manager||!player)return false;
        // CommonLibSSE-NG BGSSaveLoadManager::currentPlayerID at 0xD0.
        const auto owner=SaveOwner(manager,player);
        if(owner.empty())return fail("owner");
        const auto stampSeconds=static_cast<std::time_t>(token/1000);
        std::tm tm{};char stamp[16]{};
        if(gmtime_s(&tm,&stampSeconds)||!std::strftime(stamp,sizeof(stamp),"%Y%m%d%H%M%S",&tm))return false;
        // Use the effective native save folder to choose an ordinary save
        // number. No removal or overwrite of existing saves.
        auto probe=NativeSavePath("STMPathProbe.ess");
        if(probe.empty())return fail("path_probe");
        SavePool::Slots slots;
        uint32_t highest{};
        for(const auto& item:std::filesystem::directory_iterator(probe.parent_path()))
        {
            if(_stricmp(item.path().extension().string().c_str(),".ess"))continue;
            const auto stem=item.path().stem().string();
            if(stem.rfind("Save",0)!=0)continue;
            if(const auto entry=SavePool::Parse(stem,owner,kind);entry&&entry->Slot&&ConfirmedFiles(item.path()))
                slots.Include(*entry);
            const auto sep=stem.find('_',4);
            if(sep==std::string::npos)continue;
            uint32_t n{};const auto parsed=std::from_chars(stem.data()+4,stem.data()+sep,n);
            if(parsed.ec==std::errc{}&&parsed.ptr==stem.data()+sep)highest=(std::max)(highest,n);
        }
        if(highest>=999999999u)return fail("number_range");
        const auto slot=slots.Next(PoolLimit(kind));
        if(!slot)return fail("pool_disabled");
        const auto name=fmt::format("Save{}_{}_{}{:02}-{}_000000_{}_{}_1",
            highest+1,owner,SavePool::Marker(kind),slot,token,stamp,player->GetLevel());
        const auto path=NativeSavePath(name+".ess");
        if(path.empty()||path.parent_path()!=probe.parent_path()||std::filesystem::exists(path))return fail("ess_path");
        auto cosave=path;cosave.replace_extension(".skse");
        if(std::filesystem::exists(cosave)||HasFailureMarker(path))return fail("companion_or_marker");
        if(!SaveReady(paired))return false;
        // Arm one named request. Only the engine save pump calls the writer.
        using CoSaveStamp=uint64_t(*)();
        const auto adapter=GetModuleHandleW(L"STMCoSave.dll");
        const auto writeStamp=adapter?reinterpret_cast<CoSaveStamp>(
            GetProcAddress(adapter,"STMCoSaveWriteStamp")):nullptr;
        // Exclude the pending path even during a reentrant native callback.
        rejectedNamedSaves.insert(path);
        const bool queued=QueueNamed(name,writeStamp,[token,kind,paired,path,cosave,owner,slot,writeStamp](bool ok,bool adapterConfirmed){
            bool saved=false;
            try
            {
                // A nonempty companion does not prove that the STM records were
                // written. Require fresh successful callback evidence if supported.
                // Older/absent optional adapters retain the existing file check.
                const bool confirmed=ok&&adapterConfirmed&&CompleteFiles(path);
                if(!confirmed)RuntimeDiagnostics::RecordLazy("named_save_files",[&]{
                    return fmt::format("ess={} skse={} adapter={} required={}",
                        OrdinaryFile(path),OrdinaryFile(cosave),writeStamp!=nullptr,IsScriptExtenderLoaded());});
                if(confirmed||(!std::filesystem::exists(path)&&!std::filesystem::exists(cosave)))
                    rejectedNamedSaves.erase(path);
                else if(!MarkFailedWrite(path))
                    spdlog::warn("STM named save failure marker unavailable, excluded for this session only");
                RuntimeDiagnostics::RecordLazy("named_save_result",[&]{return fmt::format(
                    "token={} kind={} accepted={} files_confirmed={} adapter_confirmed={}",
                    token,static_cast<unsigned>(kind),ok,confirmed,adapterConfirmed);});
                if(confirmed){Evidence(kind)={token,path,owner};saved=true;}
            }
            catch(...) {MarkFailedWrite(path);}
            if(saved)spdlog::info("STM save: pair of files confirmed");
            else spdlog::warn("STM save: files unconfirmed");
            if(paired)PairedSaveClient::WriteFinished(token,saved);
            else if(saved)FinishLocalQuick(token,slot);
            else if(!(ok&&adapterConfirmed&&NativeSave::Ready()&&PairedSaveClient::RequestQuick(token,true)))
                Utils::ShowHudMessage("Запись быстрого сохранения не подтверждена. Сохранитесь через меню.");
        },[path]{return CompleteFiles(path);});
        if(!queued)rejectedNamedSaves.erase(path);
        return queued;
    }
    catch(...) {return fail("filesystem_or_format");}
}

void RotateNamed(uint64_t token,SavePool::Kind kind) noexcept
{
    auto& evidence=Evidence(kind);
    // Only after a confirmed pair, or an explicitly local quicksave.
    if(!token||evidence.Token!=token||!SaveReady(kind==SavePool::Kind::Periodic))return;
    try
    {
        const auto limit=PoolLimit(kind);
        if(!limit)return;
        auto proof=std::move(evidence);evidence={};
        const auto owner=SaveOwner(SaveManager(),PlayerCharacter::Get());
        if(owner.empty()||owner!=proof.Owner||!ConfirmedFiles(proof.Ess))return;
        const auto dir=proof.Ess.parent_path();
        if(NativeSavePath(proof.Ess.filename().string())!=proof.Ess)return;
        const auto fresh=SavePool::Parse(proof.Ess.stem().string(),owner,kind);
        if(!fresh||fresh->Token!=token)return;
        struct Candidate {SavePool::Entry Entry;std::filesystem::path Ess;};
        std::vector<Candidate> pool;
        std::unordered_set<uint64_t> tokens;
        for(const auto& item:std::filesystem::directory_iterator(dir))
        {
            const auto& path=item.path();
            if(_stricmp(path.extension().string().c_str(),".ess"))continue;
            const auto entry=SavePool::Parse(path.stem().string(),owner,kind);
            if(!entry)continue;
            // Save numbers represent local write order; remote round tokens
            // are identities, not a local chronological sequence.
            if(entry->Number>fresh->Number||NativeSavePath(path.filename().string())!=path||
                !tokens.insert(entry->Token).second)return;
            pool.push_back({*entry,path});
        }
        std::sort(pool.begin(),pool.end(),[](const auto& a,const auto& b){return a.Entry.Number<b.Entry.Number;});
        if(pool.empty()||pool.back().Ess!=proof.Ess)return;
        for(size_t i=1;i<pool.size();++i)if(pool[i-1].Entry.Number==pool[i].Entry.Number)return;
        // An incomplete save is neither a usable slot nor permission to
        // delete another usable save. Leave its files untouched.
        pool.erase(std::remove_if(pool.begin(),pool.end(),[](const auto& item){
            return !ConfirmedFiles(item.Ess);
        }),pool.end());
        if(pool.empty()||pool.back().Ess!=proof.Ess)return;
        const auto budget=SavePool::RemovalBudget(pool.size(),limit);
        for(size_t i=0;i<budget;++i)
        {
            const auto& old=pool[i];
            if(old.Entry.Number>=fresh->Number||
                NativeSavePath(old.Ess.filename().string())!=old.Ess||
                !ConfirmedFiles(proof.Ess)||!ConfirmedFiles(old.Ess))break;
            const auto companion=Companion(old.Ess);
            const bool hadCompanion=std::filesystem::exists(companion);
            std::error_code ec;
            // SKSE deletion order: remove ESS first, then its companion
            // only if the ESS was actually removed. Do not touch the new
            // file, manual/vanilla saves or unrelated extensions.
            const bool removed=std::filesystem::remove(old.Ess,ec)&&!ec;
            RuntimeDiagnostics::RecordLazy("save_rotation_ess",[&]{return fmt::format(
                "token={} old_token={} kind={} removed={}",token,old.Entry.Token,static_cast<unsigned>(kind),removed);});
            if(!removed)break;
            const bool companionRemoved=hadCompanion&&std::filesystem::remove(companion,ec)&&!ec;
            RuntimeDiagnostics::RecordLazy("save_rotation_companion",[&]{return fmt::format(
                "token={} old_token={} existed={} removed={}",token,old.Entry.Token,hadCompanion,companionRemoved);});
            if(hadCompanion&&!companionRemoved)
            {
                spdlog::warn("STM save pool: old companion retained after ESS deletion: {}",companion.string());
                break; // an orphan is safer than touching other saves
            }
        }
    }
    catch(...) {spdlog::warn("STM save pool: retention skipped");}
}

}

void NativeSave::Poll() noexcept
{
    auto request=pendingSave.load();
    if(!request||nativeSaveDepth.load())return;
    auto state=request->State.load();
    if(state==PendingSave::Waiting)
    {
        if(CurrentSave(*request)&&std::chrono::steady_clock::now()<request->Deadline)return;
        if(!request->State.compare_exchange_strong(state,PendingSave::Failed))return;
        state=PendingSave::Failed;
    }
    // The manager can return before the ESS and SKSE files are visible.
    // Probe on later frames, never sleep, rewrite, or mark an in-flight pair.
    if(state==PendingSave::Accepted&&request->Visible&&CurrentSave(*request)&&
       (!request->Stamp||(request->Before!=request->After&&(request->After&1u))))
    {
        using namespace std::chrono;
        const auto now=steady_clock::now();
        if(request->CheckUntil==steady_clock::time_point{})
            request->CheckUntil=now+seconds(3);
        if(now<request->NextCheck)return;
        bool visible=false;
        try{visible=request->Visible();}catch(...){}
        if(!visible&&now<request->CheckUntil)
        {
            request->NextCheck=now+milliseconds(100);
            return;
        }
    }
    if(state==PendingSave::Writing||!pendingSave.compare_exchange_strong(request,{}))return;
    spdlog::info("STM save: processing result");
    if(CurrentSave(*request))
        try{request->Finish(state==PendingSave::Accepted);}
        catch(...){spdlog::warn("STM save completion failed");}
}

bool NativeSave::Ready() noexcept
{return !pendingSave.load()&&SaveReady(true);}
bool NativeSave::WritePeriodic(uint64_t token) noexcept
{return WriteNamed(token,SavePool::Kind::Periodic);}
bool NativeSave::QuickReady() noexcept
{
    try{return Ready()&&PoolLimit(SavePool::Kind::Quick)!=0;}
    catch(...){return false;}
}
bool NativeSave::WriteQuick(uint64_t token) noexcept
{return QuickReady()&&WriteNamed(token,SavePool::Kind::Quick);}
bool NativeSave::HasQuick(uint64_t token) noexcept
{
    if(!token||lastQuick.Token!=token)return false;
    try{return lastQuick.Owner==SaveOwner(SaveManager(),PlayerCharacter::Get())&&ConfirmedFiles(lastQuick.Ess);}
    catch(...){return false;}
}
void NativeSave::RotatePeriodic(uint64_t token) noexcept
{RotateNamed(token,SavePool::Kind::Periodic);}
void NativeSave::RotateQuick(uint64_t token) noexcept
{RotateNamed(token,SavePool::Kind::Quick);}
void NativeSave::ResetEvidence() noexcept
{pendingSave.store({});lastPeriodic={};lastQuick={};}
