#include <TiltedOnlinePCH.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>

#include <Services/DiscoveryService.h>
#include <Services/ObjectService.h>
#include <Services/SavedInventoryEvidence.h>
#include <Services/PendingInventorySave.h>
#include <Services/LiveDropClient.h>
#include <Games/TES.h>

#include <Games/References.h>

#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESNPC.h>

#include <Events/ActorAddedEvent.h>
#include <Events/ActorRemovedEvent.h>
#include <Events/PreUpdateEvent.h>
#include <Events/GridCellChangeEvent.h>
#include <Events/CellChangeEvent.h>
#include <Events/LocationChangeEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/ConnectionErrorEvent.h>

#include <World.h>
#include <BranchInfo.h>

#if (IS_MASTER)
namespace
{
bool IsDefaultModlist(GameList<Mod>& aCurrentModlist) noexcept
{
    static const auto s_defaultModlist = std::to_array<TiltedPhoques::String>(
        {"Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", 
        "Dragonborn.esm", "_ResourcePack.esl", "SkyrimTogether.esp", "SkyrimTogetherQuestPatches.esp"}
    );

    if (aCurrentModlist.Size() != s_defaultModlist.size())
        return false;

    auto expectedMod = s_defaultModlist.begin();
    for (const auto* pCurrentMod : aCurrentModlist)
    {
        if (pCurrentMod->filename != *expectedMod)
            return false;

        ++expectedMod;
    }

    return true;
}
} // namespace
#endif

DiscoveryService::DiscoveryService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
{
    m_preUpdateConnection = m_dispatcher.sink<PreUpdateEvent>().connect<&DiscoveryService::OnUpdate>(this);
    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&DiscoveryService::OnConnected>(this);

    EventDispatcherManager::Get()->loadGameEvent.RegisterSink(this);
#ifdef TP_SKYRIM_1_6_1170
    EventDispatcherManager::Get()->resetEvent.RegisterSink(this);
#endif
}

void DiscoveryService::VisitCell(bool aForceTrigger) noexcept
{
    const PlayerCharacter* pPlayer = PlayerCharacter::Get();
    if (!pPlayer)
        return;

    // Local native cell readiness also works without a negotiated mod map.
    m_world.ctx().at<ObjectService>().ObserveLocalCell(pPlayer->GetParentCellEx());
    if (pPlayer->GetWorldSpace())
        VisitExteriorCell(aForceTrigger);
    else if (pPlayer->GetParentCellEx())
        VisitInteriorCell(aForceTrigger);

    // exactly how the game does it too
    if (m_pLocation != pPlayer->locationForm)
    {
        m_dispatcher.trigger(LocationChangeEvent());
        m_pLocation = pPlayer->locationForm;
    }
}

void DiscoveryService::VisitExteriorCell(bool aForceTrigger) noexcept
{
    const auto* pPlayer = PlayerCharacter::Get();
    auto* pWorldSpace = pPlayer ? pPlayer->GetWorldSpace() : nullptr;
    const TES* pTES = TES::Get();
    if (!pWorldSpace || !pTES) return;

    const uint32_t worldSpaceId = pWorldSpace->formID;
    const GridCellCoords gameCurrentGrid(pTES->currentGridX, pTES->currentGridY);
    const GridCellCoords gameCenterGrid(pTES->centerGridX, pTES->centerGridY);
    const bool newGrid = m_worldSpaceId != worldSpaceId || aForceTrigger;
    const bool gridChanged = newGrid || gameCenterGrid != m_centerGrid;
    const bool cellChanged = newGrid || gameCurrentGrid != m_currentGrid;
    if (!gridChanged && !cellChanged) return;

    // Both announcements need the same actual current cell. Do not advance
    // either cached observation when the native cell or mod mapping is absent.
    auto* manager = ModManager::Get();
    if (!manager) return;
    auto* pCell = pPlayer->GetParentCellEx();
    if (!pCell)
        pCell = manager->GetCellFromCoordinates(gameCurrentGrid.X, gameCurrentGrid.Y, pWorldSpace, false);
    if (!pCell) return;

    CellChangeEvent cellChangeEvent{};
    if (!m_world.GetModSystem().GetServerModId(worldSpaceId, cellChangeEvent.WorldSpaceId) ||
        !m_world.GetModSystem().GetServerModId(pCell->formID, cellChangeEvent.CellId))
        return;

    if (gridChanged)
        DetectGridCellChange(pWorldSpace, newGrid, cellChangeEvent.CellId, gameCenterGrid);

    if (cellChanged)
    {
        cellChangeEvent.CurrentCoords = gameCurrentGrid;
        RuntimeDiagnostics::RecordLazy("native_cell_observed",[&]{return fmt::format(
            "cell={} cell_mod={} world={} world_mod={} forced={}",cellChangeEvent.CellId.BaseId,
            cellChangeEvent.CellId.ModId,cellChangeEvent.WorldSpaceId.BaseId,cellChangeEvent.WorldSpaceId.ModId,newGrid);});
        m_dispatcher.trigger(cellChangeEvent);
        m_currentGrid = gameCurrentGrid;
    }
    m_interiorCellId = 0;
}

void DiscoveryService::VisitInteriorCell(bool aForceTrigger) noexcept
{
    const auto* player = PlayerCharacter::Get();
    const auto* cell = player ? player->GetParentCellEx() : nullptr;
    if (!cell) return;

    ResetCachedCellData();

    const uint32_t cellId = cell->formID;
    if (m_interiorCellId != cellId || aForceTrigger)
    {
        CellChangeEvent cellChangeEvent{};

        if (!m_world.GetModSystem().GetServerModId(cellId, cellChangeEvent.CellId))
        {
            spdlog::error("Failed to find cell id {:X}", cellId);
            return;
        }

        RuntimeDiagnostics::RecordLazy("native_cell_observed",[&]{return fmt::format(
            "cell={} cell_mod={} world=0 world_mod=0 forced={}",cellChangeEvent.CellId.BaseId,
            cellChangeEvent.CellId.ModId,aForceTrigger);});
        m_dispatcher.trigger(cellChangeEvent);
        m_interiorCellId = cellId;
    }
}

void DiscoveryService::DetectGridCellChange(TESWorldSpace* aWorldSpace, bool aNewCellGrid,
    const GameId& aPlayerCell, const GridCellCoords& aCenterGrid) noexcept
{
    GridCellChangeEvent changeEvent{};

    const uint32_t worldSpaceId = aWorldSpace->formID;
    changeEvent.WorldSpaceId = worldSpaceId;

    const int32_t startGridX = aCenterGrid.X - GridCellCoords::m_gridsToLoad / 2;
    const int32_t startGridY = aCenterGrid.Y - GridCellCoords::m_gridsToLoad / 2;

    for (int32_t i = 0; i < GridCellCoords::m_gridsToLoad; ++i)
    {
        for (int32_t j = 0; j < GridCellCoords::m_gridsToLoad; ++j)
        {
            // If it is a new cell grid, don't check for previously loaded cells.
            if (!aNewCellGrid)
            {
                if (GridCellCoords::IsCellInGridCell(m_centerGrid, {startGridX + i, startGridY + j}, false))
                    continue;
            }

            const TESObjectCELL* pCell = ModManager::Get()->GetCellFromCoordinates(startGridX + i, startGridY + j, aWorldSpace, 0);

            if (!pCell)
            {
                spdlog::warn("Cell not found at coordinates ({}, {}) in worldspace {:X}", startGridX + i, startGridY + j, aWorldSpace->formID);
                continue;
            }

            GameId cellId{};
            if (!m_world.GetModSystem().GetServerModId(pCell->formID, cellId))
            {
                spdlog::error("Failed to find cell id for form id {:X}", pCell->formID);
                continue;
            }

            changeEvent.Cells.push_back(cellId);
        }
    }

    changeEvent.PlayerCell = aPlayerCell;
    changeEvent.CenterCoords = m_centerGrid = aCenterGrid;

    m_dispatcher.trigger(changeEvent);

    m_worldSpaceId = worldSpaceId;
}

void DiscoveryService::VisitForms() noexcept
{
    static Set<uint32_t> s_previousForms;
    s_previousForms = m_forms;

    const auto visitor = [this](TESObjectREFR* apReference)
    {
        const auto formId = apReference->formID;

        if (!m_forms.count(formId))
        {
            // A native reference can be visible before its cell is resolved.
            // Leave it undiscovered so the next ordinary scan can admit it.
            if (!apReference->GetParentCellEx()) return;
            m_forms.insert(formId);
            if(auto* actor=Cast<Actor>(apReference);actor&&actor->IsDead())
                m_world.ctx().at<ObjectService>().RestorePendingCorpse(actor);

            m_dispatcher.enqueue(ActorAddedEvent(formId));
        }
        else
            s_previousForms.erase(formId);
    };

    ProcessLists* const pProcessLists = ProcessLists::Get();
    if (!pProcessLists)
        return;

    for (uint32_t i = 0; i < pProcessLists->highActorHandleArray.length; ++i)
    {
        TESObjectREFR* const pRefr = TESObjectREFR::GetByHandle(pProcessLists->highActorHandleArray[i]);
        if (pRefr)
        {
            if (pRefr->GetNiNode())
            {
                visitor(pRefr);
            }
            else if (pRefr->IsTemporary() && !pRefr->IsDeleted() && !pRefr->IsDisabled() &&
                     pRefr->parentCell && pRefr->parentCell->IsAttached())
            {
                // A captured high-process actor can rebuild its mesh in place.
                // Keep its existing registration, never discover a new one here.
                s_previousForms.erase(pRefr->formID);
            }
        }
    }

    // Not in actor holder
    if (auto* player=PlayerCharacter::Get()) visitor(player);

    // We dispatch removal events first to prevent needless reallocations
    for (uint32_t formId : s_previousForms)
    {
        // A conform can remove both the 3D and the high-process handle. Keep the
        // existing discovery entry so rebuilding it does not cancel its assignment.
        // TODO: GetById performance in loop?
        if (auto* pActor = Cast<Actor>(TESForm::GetById(formId)); pActor && !pActor->IsDeleted())
        {
            using ReconciliationStage = ActorExtension::ReconciliationStage;
            const auto cStage = pActor->GetExtension()->Reconciliation;
            const auto* pCell = pActor->GetParentCellEx();
            // A real cell detach cancels the existing operation via OnActorRemoved.
            if (cStage != ReconciliationStage::None && pCell && pCell->IsAttached())
            {
                continue;
            }
        }

        m_dispatcher.trigger(ActorRemovedEvent(formId));
        m_forms.erase(formId);
    }

    // Dispatch all adds
    m_dispatcher.update<ActorAddedEvent>();
}

void DiscoveryService::OnUpdate(const PreUpdateEvent& acUpdateEvent) noexcept
{
    TP_UNUSED(acUpdateEvent);
    // Drain before discovery may transmit a new assignment for the actor.
    std::vector<std::pair<uint32_t,uint64_t>> resets;
    {
        std::lock_guard lock(m_resetMutex);
        resets.swap(m_nativeResets);
    }
    for (const auto& [form,ticket]:resets)
        if (m_world.GetRunner().AllowsWorldTicket(ticket))
        {
            m_world.GetCharacterService().ObserveNativeReset(form);
            m_world.ctx().at<ObjectService>().ObserveNativeReset(form);
        }

    VisitCell();
    if (!resets.empty()) m_world.ctx().at<ObjectService>().FlushNativeResets();
    VisitForms();
}

void DiscoveryService::OnConnected(const ConnectedEvent& acEvent) noexcept
{
    // uGridsToLoad should always be 5, as this is what the server enforces
    auto* settings=INISettingCollection::Get();
    auto* pSetting = settings?settings->GetSetting("uGridsToLoad:General"):nullptr;
    if (pSetting && pSetting->data != 5)
    {
        ConnectionErrorEvent errorEvent{};
        errorEvent.ErrorDetail = "{\"error\": \"bad_uGridsToLoad\"}";

        m_world.GetRunner().Trigger(errorEvent);
    }

    // A forced announcement can fail while native cell data is still absent.
    // Invalidate the cached observations so ordinary discovery retries it.
    ResetCachedCellData();
    m_interiorCellId = 0;
    VisitCell(true);
}

BSTEventResult DiscoveryService::OnEvent(const TESLoadGameEvent*, const EventDispatcher<TESLoadGameEvent>*)
{
    m_world.NoteWorldLoaded();
    return BSTEventResult::kOk;
}

BSTEventResult DiscoveryService::OnEvent(const TESResetEvent* event,const EventDispatcher<TESResetEvent>*)
{
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if (m_world.IsWorldResetPending() || !runner.AllowsWorldTicket(ticket))
        return BSTEventResult::kOk;
    const auto* ref=event?event->Object:nullptr;
    if (!ref) return BSTEventResult::kOk;
    const auto form=ref->formID;
    if (!form) return BSTEventResult::kOk;
    const bool tracked=form!=0x14 && form<0xff000000 &&
        (ref->formType==FormType::Character ||
            (ref->baseForm && ref->baseForm->formType==FormType::Container));

    // The pending records may already describe the newly loaded ESS.
    // Invalidate only an observation belonging to the live native world,
    // including ordinary solo resets. Do not retain the event's reference.
    if (m_world.IsWorldResetPending() || !runner.AllowsWorldTicket(ticket))
        return BSTEventResult::kOk;
    SavedInventoryEvidence::Forget(form);
    PendingInventorySave::Erase(form); // actual reset in the live world
    LiveDropClient::ForgetNative(form);
    if (!tracked) return BSTEventResult::kOk;
    std::lock_guard lock(m_resetMutex);
    if (!m_world.IsWorldResetPending() && runner.AllowsWorldTicket(ticket))
        m_nativeResets.emplace_back(form,ticket);
    return BSTEventResult::kOk;
}

void DiscoveryService::ResetWorldTracking() noexcept
{
    {
        std::lock_guard lock(m_resetMutex);
        m_nativeResets.clear();
    }
    m_forms.clear();
    ResetCachedCellData();
    m_interiorCellId=0;
    m_pLocation=nullptr;
}

void DiscoveryService::ResetCachedCellData() noexcept
{
    m_worldSpaceId = 0;
    m_centerGrid.Reset();
    m_currentGrid.Reset();
}
