#include <TiltedOnlinePCH.h>
#include <Services/McmGameplaySettings.h>
#include <Services/TransportService.h>
#include <Services/RunnerService.h>
#include <World.h>
#include <Utils.h>
#include <GameplaySetting.h>
#include <Messages/RequestGameplaySetting.h>
#include <Structs/ServerSettings.h>
#include <Forms/TESQuest.h>
#include <Misc/GameVM.h>
#include <Misc/BSScript.h>
#include <Games/TES.h>
#include <Games/Memory.h>
#include <Interface/UI.h>
#include <atomic>

namespace
{
// Transient confirmed server values for the Papyrus VM, never authorization.
std::atomic<uint64_t> snapshot{}; // upper 32: confirmed peer ID
struct RefreshArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {out.SetSize(0);return out.size==0;}
};

void RefreshOpenMenu() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if(!World::Exists()||World::Get().IsLoadingSave()||!World::Get().IsGameThread())return;
    auto* ui=UI::Get();
    if(!ui||!ui->GetMenuOpen(BSFixedString("Journal Menu")))return;
    auto* mods=ModManager::Get();
    auto* mod=mods?mods->GetByName("SkyrimTogether.esp"):nullptr;
    auto* quest=mod&&mod->IsLoaded()?Cast<TESQuest>(TESForm::GetById(mod->GetFormId(0x4DF4))):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    constexpr auto type=static_cast<uint32_t>(FormType::QuestItem);
    const auto handle=policy&&quest?policy->GetHandleForObject(type,quest):0;
    if(!handle||!policy->HandleIsType(type,handle)||!policy->IsHandleObjectAvailable(handle)||
        policy->GetObjectForHandle(type,handle)!=quest)return;
    auto* storage=Memory::Allocate(sizeof(RefreshArguments));
    if(!storage)return;
    BSFixedString scope("STMConfigMenu"),method("RefreshSharedSettings");
    void* callback=nullptr;
    vm->DispatchMethodCall2(handle,scope,method,::new(storage) RefreshArguments,callback);
#endif
}
}

void McmGameplaySettings::Publish(const ServerSettings& s) noexcept
{
    const uint32_t bits=1u|(uint32_t(s.CanEditGameplay)<<1)|((s.Difficulty&7u)<<2)|
        (uint32_t(s.GreetingsEnabled)<<5)|(uint32_t(s.PvpEnabled)<<6)|
        (uint32_t(s.SyncPlayerCalendar)<<7)|(uint32_t(s.AutoPartyJoin)<<8)|
        (uint32_t(s.ConsoleCommandsAllowed)<<9)|((s.TimeScale&1023u)<<10)|((s.PeriodicSaveMinutes&127u)<<20)|(uint32_t(s.PairQuickSaves)<<27)|((s.QuickSaveChoice&3u)<<28);
    snapshot.store((uint64_t(s.QuickSavePeer)<<32)|bits,std::memory_order_release);
    RefreshOpenMenu();
}

void McmGameplaySettings::Reset() noexcept
{
    snapshot.store(0,std::memory_order_release);
    RefreshOpenMenu();
}
int32_t McmGameplaySettings::Read(int32_t key) noexcept
{
    const auto bits=snapshot.load(std::memory_order_acquire);
    if(!(bits&1u))return 0;
    using namespace GameplaySetting;
    switch(key)
    {
    case 0:return (bits&2u)?2:1;
    case 11:return (bits&2u)&&(bits>>32)?1:0; // admin + confirmed duo; UI only
    case Difficulty:return (bits>>2)&7u;
    case Greetings:return (bits>>5)&1u;
    case PvP:return (bits>>6)&1u;
    case Calendar:return (bits>>7)&1u;
    case AutoJoin:return (bits>>8)&1u;
    case ConsoleCommands:return (bits>>9)&1u;
    case TimeScale:return (bits>>10)&1023u;
    case PeriodicSaveMinutes:return (bits>>20)&127u;
    case PairQuickSaves:return (bits>>27)&1u;
    case QuickSaveInitiator:return (bits>>28)&3u;
    default:return 0;
    }
}

int32_t McmGameplaySettings::Submit(int32_t key,int32_t value) noexcept
{
    if(!World::Exists())return 0;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    if(!runner.AllowsWorldTicket(ticket))return 0;
    const auto confirmed=snapshot.load(std::memory_order_acquire);
    if((confirmed&3u)!=3u||!GameplaySetting::Valid(static_cast<uint32_t>(key),static_cast<uint32_t>(value)))return 0;
    const auto peer=static_cast<uint32_t>(confirmed>>32);
    if(key==GameplaySetting::QuickSaveInitiator&&(!peer||value<0||value>2))return 0;
    if(!runner.AllowsWorldTicket(ticket))return 0;
    runner.Queue([key,value,peer,ticket]{
        if(!World::Exists())return;
        auto& world=World::Get();
        // Queue itself takes a fresh ticket. Also require the original
        // settings observation's ticket, even if a rebind raced enqueue.
        if(!world.GetRunner().AllowsWorldTicket(ticket)||world.IsWorldResetPending()||
            world.IsLoadingSave()||!world.GetTransport().IsOnline()||!world.GetServerSettings().CanEditGameplay)return;
        RequestGameplaySetting request;request.Key=static_cast<uint32_t>(key);request.Value=static_cast<uint32_t>(value);
        if(key==GameplaySetting::QuickSaveInitiator)
        {
            // Do not turn a queued "peer" click into an assignment to a
            // different player. Use the actual confirmed member identity.
            if(world.GetServerSettings().QuickSavePeer!=peer)return;
            request.Value=value==1?world.GetTransport().GetLocalPlayerId():value==2?peer:0;
            if(value&&!request.Value)return;
        }
        if(!world.GetTransport().Send(request))
        {
            RefreshOpenMenu();
            Utils::ShowHudMessage("Не удалось отправить настройку STM на сервер.");
        }
    });
    return 1;
}
