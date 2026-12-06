#include <Services/ObjectService.h>
#include <Services/NativeTrade.h>

#include <World.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/CellChangeEvent.h>
#include <Services/HomeInstance.h>
#include <Services/Workbench.h>
#include <Services/CampaignAccess.h>
#include <Services/PapyrusService.h>
#include <Structs/EstateDoor.h>
#include <Events/ActivateEvent.h>
#include <Events/LockChangeEvent.h>
#include <Events/ScriptAnimationEvent.h>
#include <Messages/ServerTimeSettings.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>

#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <ExtraData/ExtraDataList.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/BGSEncounterZone.h>
#include <Forms/TESFaction.h>
#include <Games/TES.h>

#include <inttypes.h>

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport)
    : m_world(aWorld)
    , m_transport(aTransport)
{
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&ObjectService::OnDisconnected>(this);
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&ObjectService::OnUpdate>(this);
    m_cellChangeConnection = aDispatcher.sink<CellChangeEvent>().connect<&ObjectService::OnCellChange>(this);
    m_onActivateConnection = aDispatcher.sink<ActivateEvent>().connect<&ObjectService::OnActivate>(this);
    m_activateConnection = aDispatcher.sink<NotifyActivate>().connect<&ObjectService::OnActivateNotify>(this);
    m_lockChangeConnection = aDispatcher.sink<LockChangeEvent>().connect<&ObjectService::OnLockChange>(this);
    m_lockChangeNotifyConnection = aDispatcher.sink<NotifyLockChange>().connect<&ObjectService::OnLockChangeNotify>(this);
    m_assignObjectConnection = aDispatcher.sink<AssignObjectsResponse>().connect<&ObjectService::OnAssignObjectsResponse>(this);
    m_scriptAnimationConnection = aDispatcher.sink<ScriptAnimationEvent>().connect<&ObjectService::OnScriptAnimationEvent>(this);
    m_scriptAnimationNotifyConnection = aDispatcher.sink<NotifyScriptAnimation>().connect<&ObjectService::OnNotifyScriptAnimation>(this);

    EventDispatcherManager::Get()->activateEvent.RegisterSink(this);
    EventDispatcherManager::Get()->fastTravelEndEvent.RegisterSink(this);
}

bool IsPlayerHome(const TESObjectCELL* pCell) noexcept
{
    if (pCell && pCell->loadedCellData && pCell->loadedCellData->encounterZone)
    {
        // Only return true if cell has the NoResetZone encounter zone
        if (pCell->loadedCellData->encounterZone->formID == 0xf90b1)
        {
            switch (pCell->formID)
            {
            case 0xeec55: // one known exception: Sinderion's Field Lab
                return false;
            default: return true;
            }
        }
    }

    return false;
}

// Find each loaded faction's containers for a jailed player's belongings and stolen items.
// Do not sync them: each player's items must stay separate (#700).
// Only compare the container pointers; never read through them.
Set<const TESObjectREFR*> GetPlayerStashContainers() noexcept
{
    Set<const TESObjectREFR*> containers{};

    ModManager* pModManager = ModManager::Get();
    if (!pModManager)
        return containers;

    for (const TESFaction* pFaction : pModManager->factions)
    {
        if (!pFaction)
            continue;

        if (pFaction->crimeData.playerInventoryContainer)
            containers.insert(pFaction->crimeData.playerInventoryContainer);

        if (pFaction->crimeData.stolenGoodsContainer)
            containers.insert(pFaction->crimeData.stolenGoodsContainer);
    }

    return containers;
}

bool ShouldSyncObject(const TESObjectREFR* apObject, const Set<const TESObjectREFR*>& acPlayerStashContainers) noexcept
{
    if (!apObject || NativeTrade::IsProxy(apObject) || NativeTrade::IsSharedContainer(apObject))
        return false;

    if (acPlayerStashContainers.contains(apObject))
        return false;

    // Quest chests that take the player's whole inventory without going through faction crime data.
    switch (apObject->formID)
    {
    case 0x39CF1: // Don't sync the chest in the "Diplomatic Immunity" quest
        return false;
    case 0x3EF03: // ...as well as in the "No One Escapes Cidhna Mine" quest
        return false;
    default:
        return true;
    }
}

// Ordinary world geometry is local in a campaign. Keep object entities and
// container inventories on the existing shared route. This is not a filter
// for quest stages, NPC interactions, item pickups or furniture leases.
static bool LocalPhysicalWorld()
{
    return CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Disabled;
}
static bool LocalPhysicalActivation(const TESObjectREFR* object)
{
    if (!object||!object->baseForm||!LocalPhysicalWorld()) return false;
    switch (static_cast<uint8_t>(object->baseForm->formType))
    {
    case 0x18: // ACTI: switches, levers, pressure plates, other activators
    case 0x19: // TACT
    case 0x1C: // CONT
    case 0x1D: // DOOR
    case 0x22: // STAT
    case 0x23: // SCOL
    case 0x24: // MSTT
        return true;
    default:
        return false;
    }
}

void ObjectService::ResetWorldTracking() noexcept
{
    m_pendingEstateDoors.clear();
    m_localEstateDoors.clear();
    m_estateDoorCell = 0;
    m_estateDoorRetryAt = {};
}

void ObjectService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    ResetWorldTracking();

    // Server object IDs are connection-scoped. Remove the entire entities
    // rather than leaving doors/containers in the actor discovery view.
    const auto view=m_world.view<ObjectComponent>();
    Vector<entt::entity> objects(view.begin(),view.end());
    for (auto entity:objects) if (m_world.valid(entity)) m_world.destroy(entity);
}

void ObjectService::OnCellChange(const CellChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    TESObjectCELL* pCell = pPlayer?pPlayer->parentCell:nullptr;
    if (!pCell || pCell->formID != m_estateDoorCell)
    {
        ResetWorldTracking();
        m_estateDoorCell = pCell ? pCell->formID : 0;
    }
    if (!pCell) return;

    if (HomeInstance::ManagedCell(pCell->formID)) return;
    // Keep STR's existing home-inventory opt-in until the durable shared
    // storage path is ready. The shared mode alone must not enable an
    // unprotected first-entrant snapshot.
    // Player homes should not be synced, so that chest contents,
    // which are often used as storage, are never accidentally wiped.
    if (!World::Get().GetServerSettings().SyncPlayerHomes && IsPlayerHome(pCell))
        return;

    GameId cellId{};
    if (!m_world.GetModSystem().GetServerModId(pCell->formID, cellId))
    {
        spdlog::error("Server cell id not found for cell form id {:X}", pCell->formID);
        return;
    }

    GameId worldSpaceId{};
    if (TESWorldSpace* pWorldSpace = pPlayer->GetWorldSpace())
    {
        if (!m_world.GetModSystem().GetServerModId(pWorldSpace->formID, worldSpaceId))
        {
            spdlog::error("Server world space id not found for world space form id {:X}", pWorldSpace->formID);
            return;
        }
    }

    Vector<FormType> formTypes = {FormType::Container, FormType::Door};
    // Door seemed to be at the wrong form id (29, now 32), verify this.
    Vector<TESObjectREFR*> objects = pCell->GetRefsByFormTypes(formTypes);

    AssignObjectsRequest request{};

    const Set<const TESObjectREFR*> playerStashContainers = GetPlayerStashContainers();

    for (TESObjectREFR* pObject : objects)
    {
        if (NativeTrade::EstateInteriorContainer(pObject)||!ShouldSyncObject(pObject, playerStashContainers))
        {
            spdlog::warn("Excluding sync for {:X}", pObject->formID);
            continue;
        }

        ObjectData objectData{};
        objectData.CellId = cellId;
        objectData.WorldSpaceId = worldSpaceId;
        objectData.CurrentCoords = GridCellCoords::CalculateGridCellCoords(pObject->position.x, pObject->position.y);

        if (!m_world.GetModSystem().GetServerModId(pObject->formID, objectData.Id))
        {
            spdlog::error("Server form id not found for object with form id {:X}", pObject->formID);
            continue;
        }

        if (!LocalPhysicalWorld())
            if (Lock* pLock = pObject->GetLock())
            {
                objectData.CurrentLockData.IsLocked = pLock->IsLocked();
                objectData.CurrentLockData.LockLevel = pLock->lockLevel;
            }

        if (pObject->baseForm->formType == FormType::Container)
            objectData.CurrentInventory = pObject->GetInventory();

        request.Objects.push_back(objectData);
    }

    m_transport.Send(request);
}

void ObjectService::OnAssignObjectsResponse(const AssignObjectsResponse& acMessage) noexcept
{
    for (const ObjectData& objectData : acMessage.Objects)
    {
        const uint32_t cObjectId = World::Get().GetModSystem().GetGameId(objectData.Id);
        TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
        if (!pObject)
        {
            spdlog::error("Object not found for form id {:X}", objectData.Id);
            continue;
        }

        if (auto* cell=pObject->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID)) continue;
        if (NativeTrade::EstateInteriorContainer(pObject)) continue; // native script stock or durable shared stock, not STR snapshot
        if (NativeTrade::IsSharedContainer(pObject)) continue; // never overwrite durable stock with a transient snapshot
        CreateObjectEntity(pObject->formID, objectData.ServerId);

        if (objectData.IsSenderFirst)
            continue;

        if (!LocalPhysicalWorld() && objectData.CurrentLockData != LockData{})
        {
            Lock* pLock = pObject->GetLock();

            if (!pLock)
            {
                pLock = pObject->CreateLock();
                if (!pLock)
                    continue;
            }

            pLock->lockLevel = objectData.CurrentLockData.LockLevel;
            pLock->SetLock(objectData.CurrentLockData.IsLocked);
            pObject->LockChange();
        }

        if (pObject->baseForm->formType == FormType::Container)
        {
            Inventory currentInventory = pObject->GetInventory();

            if (currentInventory.ContainsQuestItems())
                pObject->SetInventoryRetainingQuestItems(currentInventory, objectData.CurrentInventory);
            else
                pObject->SetInventory(objectData.CurrentInventory);
        }
    }
}

entt::entity ObjectService::CreateObjectEntity(const uint32_t acFormId, const uint32_t acServerId) noexcept
{
    const auto view = m_world.view<FormIdComponent, ObjectComponent>();

    auto it = std::find_if(view.begin(), view.end(), [acServerId, view](entt::entity entity) { return view.get<ObjectComponent>(entity).Id == acServerId; });

    if (it != view.end())
        return *it;

    entt::entity entity = m_world.create();
    spdlog::info("Created object entity, server id: {:X}, form id {:X}", acServerId, acFormId);

    m_world.emplace<FormIdComponent>(entity, acFormId);
    m_world.emplace<ObjectComponent>(entity, acServerId);

    return entity;
}

static bool SharedEstateDoor(TESObjectREFR* door) noexcept
{
    if (!door || !door->baseForm || door->baseForm->formType!=FormType::Door ||
        door->IsTemporary() || door->IsDeleted() || door->IsDisabled()) return false;
    const auto* cell=door->GetParentCellEx();
    auto* player=PlayerCharacter::Get();
    auto* extra=door->GetExtraDataList();
    const auto* lock=door->GetLock();
    return cell && player && cell==player->GetParentCellEx() && !cell->worldspace &&
        HomeInstance::SharedEstateInterior(cell->formID) && extra &&
        !extra->Contains(ExtraDataType::Teleport) && !extra->HasQuestObjectAlias() && (!lock || !lock->IsLocked());
}

static uint8_t DoorResult(TESObjectREFR::OpenState state) noexcept
{
    switch (state)
    {
    case TESObjectREFR::kOpen:
    case TESObjectREFR::kOpening: return EstateDoor::Open;
    case TESObjectREFR::kClosed:
    case TESObjectREFR::kClosing: return EstateDoor::Closed;
    default: return 0;
    }
}

void ObjectService::OnActivate(const ActivateEvent& acEvent) noexcept
{
    if (acEvent.ActivateFlag)
    {
        acEvent.pObject->Activate(acEvent.pActivator, acEvent.Unk1, acEvent.pObjectToGet, acEvent.Count, acEvent.DefaultProcessing);
    }

    if (!m_transport.IsConnected()) return;
    if (SharedEstateDoor(acEvent.pObject) && acEvent.pActivator==PlayerCharacter::Get())
    {
        if (acEvent.ObservedEstateActivation)
            ObserveEstateDoor(*acEvent.pObject, DoorResult(acEvent.PreActivationOpenState),
                DoorResult(acEvent.PostActivationOpenState));
        return;
    }

    // Managed interiors use the journal; never publish an unscoped activation.
    if (auto* cell=acEvent.pObject->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID)&&
        !Workbench::OrdinaryRoute(acEvent.pObject)) return;
    if (LocalPhysicalActivation(acEvent.pObject))
        return;

    // An unavailable Papyrus state is not evidence that two doors agree.
    if (acEvent.pObject->baseForm && acEvent.pObject->baseForm->formType == FormType::Door &&
        acEvent.PreActivationOpenState == TESObjectREFR::kNone)
        return;

    if (Lock* pLock = acEvent.pObject->GetLock())
    {
        if (pLock->flags & 0xFF)
            return;
    }

    ActivateRequest request;

    if (!m_world.GetModSystem().GetServerModId(acEvent.pObject->formID, request.Id))
    {
        spdlog::error("Server form id not found for object form id {:X}", acEvent.pObject->formID);
        return;
    }

    TESObjectCELL* pCell = acEvent.pObject->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", acEvent.pObject->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id not found for cell form id {:X}", pCell->formID);
        return;
    }

    auto view = m_world.view<FormIdComponent>();
    const auto pEntity = std::find_if(std::begin(view), std::end(view), [id = acEvent.pActivator->formID, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (pEntity == std::end(view))
    {
        // spdlog::error("Activator entity not found for form id {:X}", acEvent.pActivator->formID);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*pEntity);
    if (!serverIdRes.has_value())
        return;

    request.ActivatorId = serverIdRes.value();
    request.PreActivationOpenState = acEvent.PreActivationOpenState;

    m_transport.Send(request);
}

void ObjectService::ObserveEstateDoor(TESObjectREFR& door, uint8_t before, uint8_t after) noexcept
{
    if (!before || m_world.IsLoadingSave()) return;
    const auto cell = door.GetParentCellEx()->formID;
    if (m_estateDoorCell != cell)
    {
        ResetWorldTracking();
        m_estateDoorCell = cell;
    }

    if (after && after != before)
    {
        m_localEstateDoors.erase(door.formID);
        PublishEstateDoor(door, after);
        return;
    }

    // Native activation succeeded, but may start its animation on a later frame.
    m_localEstateDoors.insert_or_assign(door.formID, EstateDoorObservation{
        before, std::chrono::steady_clock::now() + std::chrono::seconds(1)});
}

void ObjectService::QueueEstateDoor(uint32_t form, uint8_t state) noexcept
{
    auto* player = PlayerCharacter::Get();
    const auto* cell = player ? player->GetParentCellEx() : nullptr;
    if (!form || !cell || cell->worldspace || !m_transport.IsConnected() || m_world.IsLoadingSave()) return;
    if (m_estateDoorCell != cell->formID)
    {
        ResetWorldTracking();
        m_estateDoorCell = cell->formID;
    }
    m_pendingEstateDoors.insert_or_assign(form, state);
    m_estateDoorRetryAt = {};
}

void ObjectService::PublishEstateDoor(TESObjectREFR& door, uint8_t state) noexcept
{
    ActivateRequest request{};
    auto& mods = m_world.GetModSystem();
    if (!mods.GetServerModId(door.formID, request.Id) ||
        !mods.GetServerModId(door.GetParentCellEx()->formID, request.CellId)) return;
    request.PreActivationOpenState = state;
    if (m_transport.Send(request))
        m_pendingEstateDoors.erase(door.formID);
}

void ObjectService::OnUpdate(const UpdateEvent&) noexcept
{
    if (m_pendingEstateDoors.empty() && m_localEstateDoors.empty()) return;
    auto* player = PlayerCharacter::Get();
    const auto* cell = player ? player->GetParentCellEx() : nullptr;
    if (!cell || cell->formID != m_estateDoorCell || m_world.IsLoadingSave() || !m_transport.IsConnected())
    {
        ResetWorldTracking();
        return;
    }

    auto now = std::chrono::steady_clock::now();
    const bool attached = HomeInstance::SharedEstateInterior(cell->formID) && cell->IsAttached();
    for (auto it = m_localEstateDoors.begin(); it != m_localEstateDoors.end();)
    {
        if (now >= it->second.Expires)
        {
            it = m_localEstateDoors.erase(it);
            continue;
        }
        auto* door = attached ? Cast<TESObjectREFR>(TESForm::GetById(it->first)) : nullptr;
        if (door && door->GetNiNode() && SharedEstateDoor(door))
        {
            const auto actual = DoorResult(door->GetOpenState());
            if (actual && actual != it->second.Before)
            {
                PublishEstateDoor(*door, actual);
                it = m_localEstateDoors.erase(it);
                continue;
            }
        }
        ++it;
    }

    if (m_pendingEstateDoors.empty() || !attached) return;
    if (now < m_estateDoorRetryAt) return;
    m_estateDoorRetryAt = now + std::chrono::milliseconds(250);

    for (auto it = m_pendingEstateDoors.begin(); it != m_pendingEstateDoors.end();)
    {
        // A remote SetOpen must never be reported as a result of a local activation.
        if (m_localEstateDoors.contains(it->first))
        {
            ++it;
            continue;
        }
        auto* door = Cast<TESObjectREFR>(TESForm::GetById(it->first));
        if (!door || !door->GetNiNode())
        {
            ++it;
            continue;
        }
        if (!SharedEstateDoor(door))
        {
            it = m_pendingEstateDoors.erase(it);
            continue;
        }

        const auto actual = door->GetOpenState();
        const auto desired = it->second;
        if ((actual == TESObjectREFR::kOpen && desired == EstateDoor::Open) ||
            (actual == TESObjectREFR::kClosed && desired == EstateDoor::Closed))
        {
            spdlog::info("STM estate door {:X}: observed state {} in cell {:X}",it->first,desired,m_estateDoorCell);
            it = m_pendingEstateDoors.erase(it);
            continue;
        }
        // A door already moving in the right direction only needs readback.
        if (actual != TESObjectREFR::kNone && DoorResult(actual) != desired)
            if (const auto* setOpen = PapyrusService::Get("ObjectReference", "SetOpen"))
                PapyrusFunction<void, TESObjectREFR, bool>{setOpen}(door, desired == EstateDoor::Open);
        ++it;
    }
}

void ObjectService::OnActivateNotify(const NotifyActivate& acMessage) noexcept
{
    const uint32_t cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    if (EstateDoor::Result(acMessage.PreActivationOpenState))
    {
        QueueEstateDoor(cObjectId, acMessage.PreActivationOpenState);
        return;
    }
    TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to activate.");
        return;
    }

    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ActivatorId);
    if (!pActor)
    {
        spdlog::error("{}: could not find actor server id {:X}", __FUNCTION__, acMessage.ActivatorId);
        return;
    }

    if (!pObject->baseForm||Workbench::Owns(pObject)||LocalPhysicalActivation(pObject)) return;
    if (auto* cell=pObject->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID)&&
        !Workbench::OrdinaryRoute(pObject)) return;
    if (pObject->baseForm->formType == FormType::Door)
    {
        auto remotePreActivationState = static_cast<TESObjectREFR::OpenState>(acMessage.PreActivationOpenState);
        TESObjectREFR::OpenState localState = pObject->GetOpenState();

        if (localState == TESObjectREFR::kNone || remotePreActivationState == TESObjectREFR::kNone ||
            remotePreActivationState != localState)
        {
            // The doors are unsynced at this point. If we'll Activate the one on our side
            // it'll just continue to be unsynced (open remotely, closed locally and vice versa)
            return;
        }
    }

    // unsure if these flags are the best, but these are passed with the papyrus Activate fn
    // might be an idea to have the client send the flags through NotifyActivate
    pObject->Activate(pActor, 0, nullptr, 1, 0);
}

void ObjectService::OnLockChange(const LockChangeEvent& acEvent) noexcept
{
    if (auto* object=Cast<TESObjectREFR>(TESForm::GetById(acEvent.FormId)))
        if (auto* cell=object->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID))
        return;
    if (!m_transport.IsConnected() || LocalPhysicalWorld())
        return;

    LockChangeRequest request;

    if (!m_world.GetModSystem().GetServerModId(acEvent.FormId, request.Id))
    {
        spdlog::error("Server form id for lock object not found, form id: {:X}", acEvent.FormId);
        return;
    }

    const auto* const pObject = Cast<TESObjectREFR>(TESForm::GetById(acEvent.FormId));
    if (!pObject) return;

    TESObjectCELL* pCell = pObject->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", pObject->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id for cell not found, cell form id: {:X}", pCell->formID);
        return;
    }

    request.IsLocked = acEvent.IsLocked;
    request.LockLevel = acEvent.LockLevel;

    m_transport.Send(request);
}

void ObjectService::OnLockChangeNotify(const NotifyLockChange& acMessage) noexcept
{
    const auto cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    if (cObjectId == 0)
    {
        spdlog::error("Failed to retrieve object id to (un)lock.");
        return;
    }

    auto* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to (un)lock.");
        return;
    }

    if (auto* cell=pObject->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID)) return;
    if (LocalPhysicalWorld()) return;
    auto* pLock = pObject->GetLock();

    if(!acMessage.IsLocked)
    {
        if (!pLock || !pLock->IsLocked())
            return;
    }

    if (!pLock && acMessage.IsLocked)
    {
        pLock = pObject->CreateLock();
        if (!pLock)
        {
            spdlog::error("Failed to create lock for object form id {:X}", pObject->formID);
            return;
        }
    }

    pLock->lockLevel = acMessage.LockLevel;
    pLock->SetLock(acMessage.IsLocked);
    pObject->LockChange();
}

void ObjectService::OnScriptAnimationEvent(const ScriptAnimationEvent& acEvent) noexcept
{
    ScriptAnimationRequest request{};
    request.FormID = acEvent.FormID;
    request.Animation = acEvent.Animation;
    request.EventName = acEvent.EventName;

    m_transport.Send(request);
}

void ObjectService::OnNotifyScriptAnimation(const NotifyScriptAnimation& acMessage) noexcept
{
    if (acMessage.FormID == 0)
        return;

    auto* pForm = TESForm::GetById(acMessage.FormID);
    auto* pObject = Cast<TESObjectREFR>(pForm);

    if (!pObject)
    {
        spdlog::error("Failed to fetch notify script animation object, form id: {:X}", acMessage.FormID);
        return;
    }

    if (auto* cell=pObject->GetParentCellEx();cell && HomeInstance::ManagedCell(cell->formID)) return;
    BSFixedString eventName(acMessage.EventName.c_str());
    if (acMessage.Animation == String{})
    {
        pObject->PlayAnimation(&eventName);
    }
    else
    {
        BSFixedString animation(acMessage.Animation.c_str());
        pObject->PlayAnimationAndWait(&animation, &eventName);
    }
}

BSTEventResult ObjectService::OnEvent(const TESActivateEvent* acEvent, const EventDispatcher<TESActivateEvent>* aDispatcher)
{
#if ENVIRONMENT_DEBUG
    auto view = m_world.view<ObjectComponent>();

    const auto itor = std::find_if(std::begin(view), std::end(view), [id = acEvent->object->formID, view](entt::entity entity) { return view.get<ObjectComponent>(entity).Id == id; });

    if (itor == std::end(view))
    {
        AddObjectComponent(acEvent->object);
    }
#endif

    return BSTEventResult::kOk;
}

BSTEventResult ObjectService::OnEvent(const TESFastTravelEndEvent*, const EventDispatcher<TESFastTravelEndEvent>*)
{
    m_world.GetRunner().Queue([this]() { m_world.GetOverlayService().ConfirmMarkerTravel(); });
    return BSTEventResult::kOk;
}
