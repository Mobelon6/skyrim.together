#include <Services/PlayerService.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <OverlayApp.hpp>
#include <VersionDb.h>
#include <cmath>
#include <Components.h>
#include <Forms/ActorValueInfo.h>
#include <misc/ActorValueOwner.h>

#include <World.h>

#include <Events/UpdateEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/GridCellChangeEvent.h>
#include <Events/CellChangeEvent.h>
#include <Events/PlayerDialogueEvent.h>
#include <Events/PlayerLevelEvent.h>
#include <Events/PartyJoinedEvent.h>
#include <Events/PartyLeftEvent.h>
#include <Events/BeastFormChangeEvent.h>

#include <Messages/PlayerRespawnRequest.h>
#include <Messages/NotifyPlayerRespawn.h>
#include <Messages/ShiftGridCellRequest.h>
#include <Messages/EnterExteriorCellRequest.h>
#include <Messages/EnterInteriorCellRequest.h>
#include <Messages/PlayerDialogueRequest.h>
#include <Messages/PlayerLevelRequest.h>

#include <Structs/ServerSettings.h>

#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESGlobal.h>
#include <Forms/TESQuest.h>
#include <Games/Overrides.h>
#include <Games/References.h>
#include <AI/AIProcess.h>
#include <EquipManager.h>
#include <Forms/TESRace.h>

PlayerService::PlayerService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&PlayerService::OnUpdate>(this);
    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&PlayerService::OnConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&PlayerService::OnDisconnected>(this);
    m_settingsConnection = m_dispatcher.sink<ServerSettings>().connect<&PlayerService::OnServerSettingsReceived>(this);
    m_notifyRespawnConnection = m_dispatcher.sink<NotifyPlayerRespawn>().connect<&PlayerService::OnNotifyPlayerRespawn>(this);
    m_gridCellChangeConnection = m_dispatcher.sink<GridCellChangeEvent>().connect<&PlayerService::OnGridCellChangeEvent>(this);
    m_cellChangeConnection = m_dispatcher.sink<CellChangeEvent>().connect<&PlayerService::OnCellChangeEvent>(this);
    m_playerDialogueConnection = m_dispatcher.sink<PlayerDialogueEvent>().connect<&PlayerService::OnPlayerDialogueEvent>(this);
    m_playerLevelConnection = m_dispatcher.sink<PlayerLevelEvent>().connect<&PlayerService::OnPlayerLevelEvent>(this);
    m_partyJoinedConnection = aDispatcher.sink<PartyJoinedEvent>().connect<&PlayerService::OnPartyJoinedEvent>(this);
    m_partyLeftConnection = aDispatcher.sink<PartyLeftEvent>().connect<&PlayerService::OnPartyLeftEvent>(this);
}

void PlayerService::OnUpdate(const UpdateEvent&) noexcept
{
    if (m_pendingDeathMode && m_transport.IsOnline() && !m_world.IsLoadingSave())
        ToggleDeathSystem(*m_pendingDeathMode);
    RetryLocation();
    RunRespawnUpdates();
    RunPostDeathUpdates();
    RunDifficultyUpdates();
    RunLevelUpdates();
    RunBeastFormDetection();
}

void PlayerService::OnConnected(const ConnectedEvent& acEvent) noexcept
{
    ResetPlayerObservations();
    // TODO: SkyrimTogether.esm
    TESGlobal* pKillMove = Cast<TESGlobal>(TESForm::GetById(0x100F19));
    if(pKillMove)pKillMove->f = 0.f;

    if (auto* enabled=Cast<TESGlobal>(TESForm::GetById(0xB8EC1)))
        enabled->f=acEvent.WorldReload&&m_world.GetPartyService().IsLeader()?1.f:0.f;
    if(acEvent.WorldReload)
        ToggleDeathSystem(m_world.GetServerSettings().DeathSystemEnabled);
}

void PlayerService::OnDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    ResetPlayerObservations();
    m_pendingGrid.reset();
    m_pendingCell.reset();
    if (m_returnNotified) ShowRescueReturn(false);
    if (m_godmodeStart) PlayerCharacter::SetGodMode(false);
    m_godmodeStart=false;
    if (!acEvent.WorldReplaced&&!acEvent.KeepSession)
    {
        if (auto* player=PlayerCharacter::Get())
        {
            if (m_previousDifficulty!=6 && Settings::GetDifficulty()) player->SetDifficulty(m_previousDifficulty);
            if (m_isDeathSystemEnabled) player->SetPlayerRespawnMode(false);
            if (m_respawnTimerStarted || m_knockdownStart)
                FadeOutGame(false,true,0.5f,true,2.f);
        }
        if (auto* pKillMove=Cast<TESGlobal>(TESForm::GetById(0x100F19))) pKillMove->f=1.f;
        if (auto* pWorldEncountersEnabled=Cast<TESGlobal>(TESForm::GetById(0xB8EC1))) pWorldEncountersEnabled->f=1.f;
    }
    // A replacement world is not modified using the old player's state.
    if(!acEvent.KeepSession)
    {
        if (m_previousGreetDistance)
            if (auto* greetDistance=Settings::GetGreetDistance()) *greetDistance=*m_previousGreetDistance;
        m_previousGreetDistance.reset();
    }
    m_pendingDeathMode.reset();
    m_isDeathSystemEnabled=false;
    m_respawnTimerStarted=m_knockdownStart=m_godmodeStart=false;
    m_rescueActive=m_rescueHeal=m_rescueReturn=m_returnNotified=m_nativeBrawl=false;
    m_peaceSince={};
    m_entryCell=0;
    m_cachedMainSpellId=m_cachedSecondarySpellId=m_cachedPowerId=0;
    m_serverDifficulty=6;
    if(!acEvent.KeepSession)m_previousDifficulty=6;
}

void PlayerService::OnServerSettingsReceived(const ServerSettings& acSettings) noexcept
{
    m_serverDifficulty = acSettings.Difficulty;
    RunDifficultyUpdates();

    if (auto* greetDistance=Settings::GetGreetDistance())
    {
        if(!acSettings.GreetingsEnabled)
        {
            if(!m_previousGreetDistance) m_previousGreetDistance=*greetDistance;
            *greetDistance=0.f;
        }
        else if(m_previousGreetDistance)
        {
            *greetDistance=*m_previousGreetDistance;
            m_previousGreetDistance.reset();
        }
    }

    if(m_pendingDeathMode || m_isDeathSystemEnabled!=acSettings.DeathSystemEnabled)
        ToggleDeathSystem(acSettings.DeathSystemEnabled);
}

void PlayerService::OnNotifyPlayerRespawn(const NotifyPlayerRespawn& acMessage) const noexcept
{
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    player->PayGold(acMessage.GoldLost);

    std::string message = fmt::format("You died and lost {} gold.", acMessage.GoldLost);
    Utils::ShowHudMessage(String(message));
}

void PlayerService::OnGridCellChangeEvent(const GridCellChangeEvent& acEvent) noexcept
{
    m_pendingGrid.reset();
    if (!m_transport.IsOnline()) return;
    ShiftGridCellRequest request{};
    if (!m_world.GetModSystem().GetServerModId(acEvent.WorldSpaceId, request.WorldSpaceId)) return;
    request.PlayerCell=acEvent.PlayerCell;
    request.CenterCoords=acEvent.CenterCoords;
    request.Cells=acEvent.Cells;
    if (!m_transport.Send(request))
    {
        m_pendingGrid=request;
        m_locationRetry=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    }
}

void PlayerService::OnCellChangeEvent(const CellChangeEvent& acEvent) noexcept
{
    if (const auto* player=PlayerCharacter::Get(); player && !player->GetWorldSpace() && !player->actorState.IsBleedingOut())
        if (const auto* cell=player->GetParentCellEx())
        {
            m_entryCell=cell->formID;
            m_entryX=player->position.x; m_entryY=player->position.y; m_entryZ=player->position.z;
        }
    m_pendingCell.reset();
    if (!m_transport.IsOnline()) return;
    if (m_pendingGrid)
    {
        if (!acEvent.WorldSpaceId || m_pendingGrid->WorldSpaceId!=acEvent.WorldSpaceId)
            m_pendingGrid.reset();
        else m_pendingGrid->PlayerCell=acEvent.CellId;
    }
    // Preserve the grid-before-cell order, including a move during retry.
    if (m_pendingGrid || !SendCell(acEvent))
    {
        m_pendingCell=acEvent;
        if (!m_pendingGrid) m_locationRetry=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    }
}

bool PlayerService::SendCell(const CellChangeEvent& cell) noexcept
{
    if (cell.WorldSpaceId)
    {
        EnterExteriorCellRequest message{};
        message.CellId=cell.CellId;
        message.WorldSpaceId=cell.WorldSpaceId;
        message.CurrentCoords=cell.CurrentCoords;
        return m_transport.Send(message);
    }
    EnterInteriorCellRequest message{};
    message.CellId=cell.CellId;
    return m_transport.Send(message);
}

void PlayerService::RetryLocation() noexcept
{
    if ((!m_pendingGrid&&!m_pendingCell)||!m_transport.IsOnline()||m_world.IsLoadingSave()) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<m_locationRetry) return;
    m_locationRetry=now+std::chrono::seconds(1);
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    GameId current{};
    if (!cell||!m_world.GetModSystem().GetServerModId(cell->formID,current)) return;
    // Discovery may still be waiting for a newly entered cell to resolve.
    // Retry only the transport, never the local object scan or entry position.
    if (m_pendingGrid)
    {
        if (m_pendingGrid->PlayerCell!=current || !m_transport.Send(*m_pendingGrid)) return;
        m_pendingGrid.reset();
    }
    if (m_pendingCell && m_pendingCell->CellId==current && SendCell(*m_pendingCell))
        m_pendingCell.reset();
}

void PlayerService::OnPlayerDialogueEvent(const PlayerDialogueEvent& acEvent) const noexcept
{
    if (!m_transport.IsConnected())
        return;

    const auto& partyService = m_world.GetPartyService();
    if (!partyService.IsInParty())
        return;

    PlayerDialogueRequest request{};
    request.Text = acEvent.Text;

    m_transport.Send(request);
}

void PlayerService::OnPlayerLevelEvent(const PlayerLevelEvent&) noexcept
{
    ReportLevel();
}

void PlayerService::OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept
{
    if (auto* enabled=Cast<TESGlobal>(TESForm::GetById(0xB8EC1)))
        enabled->f=acEvent.IsLeader?1.f:0.f;
}

void PlayerService::OnPartyLeftEvent(const PartyLeftEvent&) noexcept
{
    if (World::Get().GetTransport().IsConnected())
        if (auto* enabled=Cast<TESGlobal>(TESForm::GetById(0xB8EC1))) enabled->f=0.f;
}

void PlayerService::RunRespawnUpdates() noexcept
{
    if (!m_isDeathSystemEnabled)
        return;

    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    if (!pPlayer) return;
    // Vanilla DGIntimidateQuest owns the defeat and get-up of a brawl.
    if (const auto* brawl=Cast<TESQuest>(TESForm::GetById(0x47AE6)); brawl && !brawl->IsStopped())
    {
        if (!m_nativeBrawl)
        {
            m_nativeBrawl=true;
            pPlayer->SetNoBleedoutRecovery(false);
        }
        return;
    }
    if (m_nativeBrawl)
    {
        if (pPlayer->actorState.IsBleedingOut()) return;
        pPlayer->SetNoBleedoutRecovery(true);
        m_nativeBrawl=false;
    }
    if (InPlaceRescue(*pPlayer)) return;
    if (!pPlayer->actorState.IsBleedingOut())
    {
        m_cachedMainSpellId = pPlayer->magicItems[0] ? pPlayer->magicItems[0]->formID : 0;
        m_cachedSecondarySpellId = pPlayer->magicItems[1] ? pPlayer->magicItems[1]->formID : 0;
        m_cachedPowerId = pPlayer->equippedShout ? pPlayer->equippedShout->formID : 0;

        m_respawnTimerStarted = false;
        return;
    }

    if (!m_respawnTimerStarted)
    {
        m_respawnTimerStarted = true;
        m_respawnDeadline = std::chrono::steady_clock::now() + 5s;
        FadeOutGame(true, true, 3.0f, true, 2.0f);

        // If a player dies not by its health reaching 0, getting it up from its bleedout state isn't possible
        // just by setting its health back to max. Therefore, put it to 0.
        if (pPlayer->GetActorValue(ActorValueInfo::kHealth) > 0.f)
            pPlayer->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth, 0);

        pPlayer->PayCrimeGoldToAllFactions();
    }

    const auto cNow = std::chrono::steady_clock::now();
    if (cNow >= m_respawnDeadline)
    {
        pPlayer->RespawnPlayer();

        m_transport.Send(PlayerRespawnRequest());

        m_respawnTimerStarted = false;

        auto* pEquipManager = EquipManager::Get();
        TESForm* pSpell = TESForm::GetById(m_cachedMainSpellId);
        if (pSpell)
            pEquipManager->EquipSpell(pPlayer, pSpell, 0);
        pSpell = TESForm::GetById(m_cachedSecondarySpellId);
        if (pSpell)
            pEquipManager->EquipSpell(pPlayer, pSpell, 1);
        pSpell = TESForm::GetById(m_cachedPowerId);
        if (pSpell)
            pEquipManager->EquipShout(pPlayer, pSpell);

        m_knockdownDeadline = std::chrono::steady_clock::now() + 1500ms;
        m_knockdownStart = true;
    }
}

// Doesn't seem to respawn quite yet
void PlayerService::ObserveNativeRescueHeal() noexcept
{
    if (m_rescueActive) m_rescueHeal=true;
}

void PlayerService::ShowRescueReturn(bool visible) noexcept
{
    if (auto* app=m_world.GetOverlayService().GetOverlayApp())
    {
        auto args=CefListValue::Create();
        args->SetBool(0,visible);
        app->ExecuteAsync("rescueReturn",args);
        m_returnNotified=visible;
    }
}

bool PlayerService::CanReturnToEntrance(PlayerCharacter& player) const noexcept
{
    if (player.GetWorldSpace()) return true; // original STR exterior fallback
    const auto* cell=player.GetParentCellEx();
    return cell && m_entryCell && cell->formID==m_entryCell;
}

void PlayerService::RequestRescueReturn() noexcept
{
    auto* player=PlayerCharacter::Get();
    if (m_transport.IsOnline() && m_rescueActive && player && player->actorState.IsBleedingOut() &&
        m_world.GetPartyService().GetPartyMembers().size()!=2 && CanReturnToEntrance(*player))
        m_rescueReturn=true;
}

bool PlayerService::InRescueCombat(PlayerCharacter& player) const noexcept
{
    const auto observe=[&](uint32_t form)
    {
        if(form!=m_rescueBlocker)
        {
            m_rescueBlocker=form;
            RuntimeDiagnostics::RecordLazy("rescue_combat_source",[&]{return fmt::format(
                "player={} form={}",m_transport.GetLocalPlayerId(),form);});
        }
        return form!=0;
    };
    if (player.IsInCombat(true)) return observe(player.formID);
    const auto& party=m_world.GetPartyService().GetPartyMembers();
    if (party.size()!=2) return observe(0);
    const auto* cell=player.GetParentCellEx();
    if (!cell) return observe(0);
    auto* space=player.GetWorldSpace();
    const auto now=m_world.GetTick();
    auto view=m_world.view<RemoteComponent,FormIdComponent>();
    for (auto entity:view)
    {
        const auto& remote=view.get<RemoteComponent>(entity);
        if (!remote.HasLifeSample || remote.CombatMode!=2 || remote.BleedingOut || remote.ConfirmedDead ||
            (now>remote.LastCombatArrival && now-remote.LastCombatArrival>3000)) continue;
        const auto* peer=m_world.try_get<PlayerComponent>(entity);
        if (peer && std::find(party.begin(),party.end(),peer->Id)==party.end()) continue;
        auto* actor=Cast<Actor>(TESForm::GetById(view.get<FormIdComponent>(entity).Id));
        if (!actor || actor->IsDeleted() || actor->IsStillLoading() || actor->IsDead() || actor->IsDisabled() || !actor->GetNiNode()) continue;
        if (actor->GetParentCellEx()==cell) return observe(actor->formID);
        if (!space || actor->GetWorldSpace()!=space) continue;
        const auto delta=glm::vec3(actor->position)-glm::vec3(player.position);
        if (glm::dot(delta,delta)<=4096.f*4096.f) return observe(actor->formID);
    }
    // Local simulator's hostile NPCs also count even when the downed
    // player's own combat flag has already been cleared.
    auto locals=m_world.view<LocalComponent,FormIdComponent>();
    for (auto entity:locals)
    {
        auto* actor=Cast<Actor>(TESForm::GetById(locals.get<FormIdComponent>(entity).Id));
        if (!actor || actor==&player || actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() || actor->actorState.IsBleedingOut() || actor->IsDead() || !actor->GetNiNode() || !actor->IsInCombat()) continue;
        auto* target=actor->GetCombatTarget();
        if (!target || !target->GetExtension() || !target->GetExtension()->IsPlayer()) continue;
        if (actor->GetParentCellEx()==cell) return observe(actor->formID);
        if (!space || actor->GetWorldSpace()!=space) continue;
        const auto delta=glm::vec3(actor->position)-glm::vec3(player.position);
        if (glm::dot(delta,delta)<=4096.f*4096.f) return observe(actor->formID);
    }
    return observe(0);
}

float PlayerService::RescueMaxHealth(const PlayerCharacter& player) noexcept
{
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return 0.f;
    // Preserve native temporary modifiers to the health maximum.
    using Modifier=float(const Actor*,ActorValueOwner::ForceMode,uint32_t);
    auto* modifier=reinterpret_cast<Modifier*>(VersionDb::Get().FindAddressById(38469));
    if (!modifier) return 0.f;
    const auto max=player.GetActorPermanentValue(ActorValueInfo::kHealth)+
        modifier(&player,ActorValueOwner::ForceMode::TEMPORARY,ActorValueInfo::kHealth);
    return std::isfinite(max)&&max>0.f?max:0.f;
}

bool PlayerService::RiseFromBleedout(PlayerCharacter& player,float health) noexcept
{
    if (player.IsDead() || !player.currentProcess || !player.GetNiNode() ||
        !player.animationGraphHolder.IsReady() || !std::isfinite(health) || health<=0.f) return false;
    const uint32_t previous=(player.actorState.flags1>>21)&0xFu;
    const float before=player.GetActorValue(ActorValueInfo::kHealth);
    if (player.SetNativeLifeState(0))
    {
        player.SetNoBleedoutRecovery(false);
        player.ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,health);
        if (!player.actorState.IsBleedingOut() && !player.IsDead() &&
            std::abs(player.GetActorValue(ActorValueInfo::kHealth)-health)<0.01f)
        {
            if (player.IsInRagdollState()) player.PotentiallyFixRagdollState();
            static BSFixedString event("bleedOutStop");
            player.SendAnimationEvent(&event);
            player.InitiateGetUpPackage();
            player.SetNoBleedoutRecovery(true);
            RuntimeDiagnostics::RecordLazy("rescue_native_rise",[&]{return fmt::format(
                "player={} before={} expected={} life_state_verified=true",m_transport.GetLocalPlayerId(),before,health);});
            return true;
        }
    }
    player.SetNativeLifeState(previous);
    player.ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,before);
    player.SetNoBleedoutRecovery(true);
    return false;
}

void PlayerService::FinishRescue() noexcept
{
    // Keep STR's configured gold penalty; do not reconstruct the remote
    // player model or teleport the revived character.
    PlayerRespawnRequest request;
    request.InPlace=true;
    m_transport.Send(request);
    if (auto* player=PlayerCharacter::Get()) player->SetNoBleedoutRecovery(true);
    ShowRescueReturn(false);
    m_rescueActive=m_rescueHeal=m_rescueReturn=m_returnNotified=false;
    m_peaceSince={};
    m_respawnTimerStarted=false;
}

bool PlayerService::InPlaceRescue(PlayerCharacter& player) noexcept
{
    const bool party=m_world.GetPartyService().GetPartyMembers().size()==2;
    if (!player.actorState.IsBleedingOut())
    {
        if (m_rescueActive) FinishRescue();
        return false;
    }
    if (!party && !m_rescueActive) return false; // original STR solo path
    if (!m_rescueActive)
    {
        m_rescueActive=true;
        m_rescueHeal=m_rescueReturn=m_returnNotified=false;
        m_peaceSince={};
        m_respawnTimerStarted=false;
        const float health=player.GetActorValue(ActorValueInfo::kHealth);
        if (std::isfinite(health) && health!=0.f)
            player.ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,0.f);
        player.SetNoBleedoutRecovery(true);
        player.PayCrimeGoldToAllFactions(); // preserve upstream penalty
        RuntimeDiagnostics::RecordLazy("rescue_native_down",[&]{return fmt::format(
            "player={} health_before={}",m_transport.GetLocalPlayerId(),health);});
        Utils::ShowHudMessage("Вы упали. Напарник может вас вылечить.");
    }
    if (party) m_rescueReturn=false;
    const bool offerReturn=!party && CanReturnToEntrance(player);
    if (offerReturn!=m_returnNotified)
    {
        ShowRescueReturn(offerReturn);
        if (offerReturn) Utils::ShowHudMessage("Напарник отключился. Возврат доступен в меню кооператива.");
    }
    if (m_rescueReturn && offerReturn)
    {
        auto* cell=player.GetParentCellEx();
        if (cell && !player.GetWorldSpace() && cell->formID==m_entryCell)
        {
            if (!RiseFromBleedout(player,RescueMaxHealth(player))) return true;
            player.MoveTo(cell,NiPoint3(glm::vec3(m_entryX,m_entryY,m_entryZ)));
            FinishRescue();
            return true;
        }
        // Only use the original STR exterior respawn where no interior
        // entrance marker is required. Never guess a COC point.
        if (!player.GetWorldSpace()) return true;
        player.RespawnPlayer();
        m_transport.Send(PlayerRespawnRequest());
        ShowRescueReturn(false);
        m_rescueActive=m_rescueHeal=m_rescueReturn=m_returnNotified=false;
        m_peaceSince={};
        return true;
    }
    if (m_rescueHeal)
    {
        const float health=player.GetActorValue(ActorValueInfo::kHealth);
        if (health>0.f && RiseFromBleedout(player,health))
        {
            FinishRescue();
            return true;
        }
    }
    const auto now=std::chrono::steady_clock::now();
    if (InRescueCombat(player)) m_peaceSince={};
    else
    {
        if (m_peaceSince==decltype(m_peaceSince){}) m_peaceSince=now;
        if (now-m_peaceSince>=10s)
        {
            const float target=RescueMaxHealth(player)*0.20f;
            if (target>0.f && RiseFromBleedout(player,target)) FinishRescue();
        }
    }
    return true;
}

void PlayerService::RunPostDeathUpdates() noexcept
{
    if (!m_isDeathSystemEnabled)
        return;

    // If a player dies in ragdoll, it gets stuck.
    // This code ragdolls the player again upon respawning.
    // It also makes the player invincible for 10 seconds.
    const auto cNow = std::chrono::steady_clock::now();
    if (m_knockdownStart && cNow >= m_knockdownDeadline)
    {
        PlayerCharacter* pPlayer = PlayerCharacter::Get();

        if (!pPlayer) return;
        PlayerCharacter::SetGodMode(true);
        m_godmodeStart = true;

        if (pPlayer->currentProcess) pPlayer->currentProcess->KnockExplosion(pPlayer, &pPlayer->position, 0.f);

        FadeOutGame(false, true, 0.5f, true, 2.f);

        m_godmodeDeadline = std::chrono::steady_clock::now() + 10s;
        m_knockdownStart = false;
    }

    if (m_godmodeStart && cNow >= m_godmodeDeadline)
    {
        PlayerCharacter::SetGodMode(false);

        m_godmodeStart = false;
    }
}

void PlayerService::RunDifficultyUpdates() noexcept
{
    if (!m_transport.IsConnected() || m_serverDifficulty<0 || m_serverDifficulty>5) return;
    auto* player=PlayerCharacter::Get();
    auto* setting=Settings::GetDifficulty();
    if (!player || !setting) return;
    if (m_previousDifficulty==6) m_previousDifficulty=*setting;
    player->SetDifficulty(m_serverDifficulty);
}

void PlayerService::ResetPlayerObservations() noexcept
{
    m_reportedLevel.reset();
    m_lastRaceFormId=0;
    m_levelPoll=m_racePoll={};
}

void PlayerService::ReportLevel() noexcept
{
    if (!m_transport.IsConnected()||m_world.IsLoadingSave()) return;
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    const auto level=player->GetLevel();
    if (m_reportedLevel&&*m_reportedLevel==level) return;
    PlayerLevelRequest request{};
    request.NewLevel=level;
    if (m_transport.Send(request)) m_reportedLevel=level;
}

void PlayerService::RunLevelUpdates() noexcept
{
    if (!m_transport.IsConnected()) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<m_levelPoll) return;
    m_levelPoll=now+1000ms;
    ReportLevel();
}

void PlayerService::RunBeastFormDetection() noexcept
{
    if (!m_transport.IsConnected()||m_world.IsLoadingSave()) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<m_racePoll) return;
    m_racePoll=now+250ms;
    auto* player=PlayerCharacter::Get();
    if (!player||!player->race) return;
    const auto race=player->race->formID;
    if (race==m_lastRaceFormId) return;
    if (race==0x200283A||race==0xCDD84)
    {
        // A reloaded/authenticated player is not necessarily assigned yet.
        // Leave the observation pending until the local actor is registered.
        auto view=m_world.view<FormIdComponent,LocalComponent>();
        const auto it=std::find_if(view.begin(),view.end(),[view](auto entity){
            return view.get<FormIdComponent>(entity).Id==0x14;
        });
        if (it==view.end()) return;
        m_world.GetDispatcher().trigger(BeastFormChangeEvent());
    }
    m_lastRaceFormId=race;
}

void PlayerService::ToggleDeathSystem(bool aSet) noexcept
{
    if (!aSet)
    {
        if (m_godmodeStart) PlayerCharacter::SetGodMode(false);
        if (m_respawnTimerStarted || m_knockdownStart) FadeOutGame(false,true,0.5f,true,2.f);
        if (m_returnNotified) ShowRescueReturn(false);
        m_respawnTimerStarted=m_knockdownStart=m_godmodeStart=false;
        m_rescueActive=m_rescueHeal=m_rescueReturn=m_returnNotified=m_nativeBrawl=false;
        m_peaceSince={};
        m_isDeathSystemEnabled=false;
    }
    auto* player=PlayerCharacter::Get();
    if (!player)
    {
        m_pendingDeathMode=aSet;
        return;
    }
    m_pendingDeathMode.reset();
    player->SetPlayerRespawnMode(aSet);
    m_isDeathSystemEnabled=aSet;
}
