#include <TiltedOnlinePCH.h>

#include <SaveLoad.h>
#include <Games/Overrides.h>

#include <Forms/TESForm.h>

#include <World.h>
#include <VersionDb.h>
#include <Games/NativeSave.h>
#include <PlayerCharacter.h>
#include <Forms/TESNPC.h>
#include <Forms/TESObjectCELL.h>
#include <Interface/UI.h>
#include <AI/Movement/PlayerControls.h>
#include <array>
#include <atomic>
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
    return original(args...); // always preserve the native result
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
bool ObserveSave(BGSSaveLoadManager* manager,int32_t device,uint32_t stats,const char* name)
{
    nativeSaveDepth.fetch_add(1,std::memory_order_acq_rel);
    struct Guard{~Guard(){nativeSaveDepth.fetch_sub(1,std::memory_order_acq_rel);}} guard;
    return realSaveRequest(manager,device,stats,name); // ordinary saves are never gated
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
    // Same native path utility already established in the donor, without
    // Documents-directory guesses, alternate paths or save-content parsing.
    auto& db=VersionDb::Get();
    using GetUtility=void*();
    using PreparePath=int(void*,const char*,char*,bool,bool);
    auto* get=reinterpret_cast<GetUtility*>(db.FindAddressById(109278));
    if(!ExecutableAddress(reinterpret_cast<const void*>(get)))return {};
    auto* utility=get();
    if(!utility)return {};
    auto** table=*reinterpret_cast<void***>(utility);
    if(!table||table!=reinterpret_cast<void**>(db.FindAddressById(255912))||
        !ExecutableAddress(table[2]))return {};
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
});
}

bool NativeSave::Ready() noexcept
{
    if(!World::Exists()||!SaveManager()||nativeSaveDepth.load(std::memory_order_acquire))return false;
    auto& world=World::Get();
    if(!world.IsGameThread()||world.IsLoadingSave()||world.GetTransport().AtTitle())return false;
    auto* p=PlayerCharacter::Get();auto* ui=UI::Get();
    if(!p||!ui||!p->GetNiNode()||!p->GetParentCellEx()||!p->GetParentCellEx()->IsAttached()||
        p->IsDead()||p->actorState.IsBleedingOut()||p->IsInCombat()||
        ui->numPausesGame||ui->numDisablePauseMenu||ui->IsUnpausedMenuOpen()||
        !BSInputEnableManager::IsMovementControlsEnabled()||world.GetOverlayService().GetActive())return false;
    for(const char* menu:{"Main Menu","Loading Menu","Dialogue Menu","Journal Menu","Sleep/Wait Menu",
        "MapMenu","ContainerMenu","BarterMenu","Crafting Menu","RaceSex Menu","Lockpicking Menu"})
        if(ui->GetMenuOpen(BSFixedString(menu)))return false;
    return true;
}

bool NativeSave::WritePeriodic(uint64_t token) noexcept
{
    if(!token||!Ready())return false;
    try
    {
        auto* manager=SaveManager();auto* player=PlayerCharacter::Get();
        if(!manager||!player)return false;
        // CommonLibSSE-NG BGSSaveLoadManager::currentPlayerID at 0xD0.
        uint64_t id{};std::memcpy(&id,reinterpret_cast<const uint8_t*>(manager)+0xD0,sizeof(id));
        auto* base=Cast<TESNPC>(player->baseForm);
        const auto hex=base?HexName(base->fullName.value.AsAscii()):std::string{};
        if(!id||hex.empty())return false;
        const auto stampSeconds=static_cast<std::time_t>(token/1000);
        std::tm tm{};char stamp[16]{};
        if(gmtime_s(&tm,&stampSeconds)||!std::strftime(stamp,sizeof(stamp),"%Y%m%d%H%M%S",&tm))return false;
        // Use the effective native save folder to choose an ordinary save
        // number. No removal or overwrite of existing saves.
        auto probe=NativeSavePath("STMPathProbe.ess");
        if(probe.empty())return false;
        uint32_t highest{};
        for(const auto& item:std::filesystem::directory_iterator(probe.parent_path()))
        {
            if(_stricmp(item.path().extension().string().c_str(),".ess"))continue;
            const auto stem=item.path().stem().string();
            if(stem.rfind("Save",0)!=0)continue;
            const auto sep=stem.find('_',4);
            if(sep==std::string::npos)continue;
            uint32_t n{};const auto parsed=std::from_chars(stem.data()+4,stem.data()+sep,n);
            if(parsed.ec==std::errc{}&&parsed.ptr==stem.data()+sep)highest=(std::max)(highest,n);
        }
        if(highest>=999999999u)return false;
        const auto name=fmt::format("Save{}_{:08X}_{:X}_{}_STMPeriodic-{}_000000_{}_{}_1",
            highest+1,static_cast<uint32_t>(id),static_cast<uint32_t>(id>>32),hex,token,stamp,player->GetLevel());
        const auto path=NativeSavePath(name+".ess");
        if(path.empty()||path.parent_path()!=probe.parent_path()||std::filesystem::exists(path))return false;
        auto cosave=path;cosave.replace_extension(".skse");
        if(std::filesystem::exists(cosave)||!Ready())return false;
        // Invoke the original engine save with the same full-save arguments
        // used by SKSE. Its refusal is respected; SKSE's call-site remains.
        const bool ok=ObserveSave(manager,2,0,name.c_str());
        // A successful request alone is not proof of an ESS. The unique
        // target was absent before the call; confirm an actual nonempty file.
        return ok&&std::filesystem::is_regular_file(path)&&std::filesystem::file_size(path)>0;
    }
    catch(...) {return false;}
}
