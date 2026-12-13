#include <Services/InventoryService.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/LiveDropClient.h>
#include <Services/RunnerService.h>
#include <Services/ObjectService.h>
#include <Services/NativeTrade.h>
#include <Services/PendingInventorySave.h>
#include <climits>

#include <Messages/RequestObjectInventoryChanges.h>
#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/NotifyDrawWeapon.h>

#include <Events/UpdateEvent.h>
#include <Events/InventoryChangeEvent.h>
#include <Events/EquipmentChangeEvent.h>

#include <World.h>
#include <Systems/OwnershipSystem.h>
#include <Games/Skyrim/Interface/UI.h>
#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <Actor.h>
#include <Structs/ObjectData.h>
#include <Forms/TESWorldSpace.h>
#include <Games/TES.h>
#include <Games/Overrides.h>
#include <EquipManager.h>
#include <Games/ActorExtension.h>
#include <Forms/TESNPC.h>
#include <DefaultObjectManager.h>

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&InventoryService::OnUpdate>(this);
    m_inventoryConnection = m_dispatcher.sink<InventoryChangeEvent>().connect<&InventoryService::OnInventoryChangeEvent>(this);
    m_equipmentConnection = m_dispatcher.sink<EquipmentChangeEvent>().connect<&InventoryService::OnEquipmentChangeEvent>(this);
    m_inventoryChangeConnection = m_dispatcher.sink<NotifyInventoryChanges>().connect<&InventoryService::OnNotifyInventoryChanges>(this);
    m_equipmentChangeConnection = m_dispatcher.sink<NotifyEquipmentChanges>().connect<&InventoryService::OnNotifyEquipmentChanges>(this);
    m_inventorySnapshotConnection = m_dispatcher.sink<NotifyInventorySnapshot>().connect<&InventoryService::OnNotifyInventorySnapshot>(this);
}

void InventoryService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    RunWeaponStateUpdates();
    LiveDropClient::Update(m_world);
}

void InventoryService::OnInventoryChangeEvent(const InventoryChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected() || m_world.IsLoadingSave())
        return;

    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(acEvent.FormId));
    if (NativeTrade::IsServiceContainer(ref)) return;
    if (ref && ref->baseForm && ref->baseForm->formType==FormType::Container && !ref->IsTemporary())
    {
        auto& objects=m_world.ctx().at<ObjectService>();
        const auto id=objects.SharedContainerId(ref,acEvent.NativeVendorStock);
        if (!id) return;
        RequestInventoryChanges request{};
        request.ContainerId=id;
        request.Item=acEvent.Item;
        request.UpdateClients=acEvent.UpdateClients;
        m_transport.Send(request);
        if(acEvent.NativeVendorStock)objects.ObserveVendorMutation(ref->formID);
        return;
    }

    auto view = m_world.view<FormIdComponent>();

    const auto iter = std::find_if(std::begin(view), std::end(view), [view, formId = acEvent.FormId](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (iter == std::end(view))
        return;

    uint32_t serverId = 0;
    uint32_t ownershipEpoch = 0;
    if (Cast<Actor>(TESForm::GetById(acEvent.FormId)))
    {
        // The player's own changes to someone else's actor (looting, pickpocketing) are relayed to its owner
        const auto ownership = OwnershipSystem::GetOutgoingOwnership(m_world, *iter, acEvent.IsPlayerTransfer);
        if (!ownership)
        {
            spdlog::debug("Discarded an inventory change for actor {:X} that isn't owned locally (item {:X}, count {})", acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count);
            return;
        }

        serverId = ownership->ServerId;
        ownershipEpoch = ownership->OwnershipEpoch;
    }
    else
    {
        const std::optional<uint32_t> serverIdRes = Utils::GetServerId(*iter);
        if (!serverIdRes)
        {
            spdlog::warn(
                "Discarded inventory change for form {:X} because it has no server entity (item {:X}, count {})", acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count);
            return;
        }
        serverId = *serverIdRes;
    }

    RequestInventoryChanges request;
    request.ServerId = serverId;
    request.OwnershipEpoch = ownershipEpoch;
    request.Item = acEvent.Item;
    request.Drop = acEvent.Drop;
    request.UpdateClients = acEvent.UpdateClients;
    request.Ground=acEvent.Ground;

    const bool sent=m_transport.Send(request);
    if(request.Ground.Token)RuntimeDiagnostics::RecordLazy("drop_send",[&]{return fmt::format(
        "token={} player={} entity={} epoch={} base={} mod={} count={} drop={} sent={}",
        request.Ground.Token,m_transport.GetLocalPlayerId(),request.ServerId,request.OwnershipEpoch,
        request.Item.BaseId.BaseId,request.Item.BaseId.ModId,request.Item.Count,request.Drop,sent);});

    spdlog::info("Sending item request, item: {:X}, count: {}, target object: {:X}", acEvent.Item.BaseId.BaseId, acEvent.Item.Count, acEvent.FormId);
}

void InventoryService::OnEquipmentChangeEvent(const EquipmentChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto iter = std::find_if(std::begin(view), std::end(view), [view, formId = acEvent.ActorId](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (iter == std::end(view))
        return;

    const auto ownership = OwnershipSystem::GetOutgoingOwnership(m_world, *iter, false);
    if (!ownership)
    {
        spdlog::debug("Discarded an equipment change for actor {:X} that isn't owned locally (item {:X})", acEvent.ActorId, acEvent.ItemId);
        return;
    }

    Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.ActorId));
    if (!pActor)
        return;

    auto& modSystem = World::Get().GetModSystem();

    RequestEquipmentChanges request;
    request.ServerId = ownership->ServerId;
    request.OwnershipEpoch = ownership->OwnershipEpoch;

    if (!modSystem.GetServerModId(acEvent.EquipSlotId, request.EquipSlotId))
        return;
    if (!modSystem.GetServerModId(acEvent.ItemId, request.ItemId))
        return;

    request.Count = acEvent.Count;
    request.Unequip = acEvent.Unequip;
    request.IsSpell = acEvent.IsSpell;
    request.IsShout = acEvent.IsShout;
    request.IsAmmo = acEvent.IsAmmo;
    request.CurrentInventory = pActor->GetEquipment();

    m_transport.Send(request);

    spdlog::info("Sending equipment request, item: {:X}, count: {}, target object: {:X}", acEvent.ItemId, acEvent.Count, acEvent.ActorId);
}

void InventoryService::OnNotifyInventoryChanges(const NotifyInventoryChanges& acMessage) noexcept
{
    if (m_world.IsLoadingSave()||!m_transport.IsOnline()) return;
    if(acMessage.Ground.Token&&acMessage.Ground.Motion==LiveDropWire::None)
        RuntimeDiagnostics::RecordLazy("drop_receive",[&]{return fmt::format(
            "token={} player={} entity={} epoch={} count={} drop={} previous={} remaining={}",
            acMessage.Ground.Token,m_transport.GetLocalPlayerId(),acMessage.ServerId,acMessage.OwnershipEpoch,
            acMessage.Item.Count,acMessage.Drop,acMessage.Ground.PreviousRemaining,acMessage.Ground.Remaining);});
    if (acMessage.ContainerId)
    {
        m_world.ctx().at<ObjectService>().OnSharedInventoryDelta(acMessage);
        return;
    }
    if (acMessage.Ground.Token&&!acMessage.Drop&&!acMessage.ServerId&&!acMessage.OwnershipEpoch&&!acMessage.Item.Count)
    {
        if(acMessage.Ground.IsPlaced())
        {
            LiveDropClient::ReceivePlaced(m_world,acMessage.Ground,acMessage.Item.BaseId);
            return;
        }
        auto loading=m_world.view<WaitingFor3D>();
        for(auto entity:loading)
            if(loading.get<WaitingFor3D>(entity).UpdatePendingDrop(acMessage.Ground))return;
        if (acMessage.Ground.Motion!=LiveDropWire::None)
            LiveDropClient::ReceiveMotion(acMessage.Ground);
        else if(acMessage.Ground.PreviousRemaining)
            LiveDropClient::ApplyRemaining(acMessage.Ground.Token,acMessage.Ground.Remaining,acMessage.Ground.PreviousRemaining);
        return;
    }
    if (acMessage.Drop&&acMessage.Ground.Token&&LiveDropClient::Seen(acMessage.Ground.Token)) return;
    if (acMessage.OwnershipEpoch != 0)
    {
        Actor* pActor = nullptr;

        const auto remoteEntity = OwnershipSystem::AcceptRemoteUpdate(m_world, acMessage.ServerId, acMessage.OwnershipEpoch);
        if (remoteEntity)
        {
            // The spawn request's inventory replaces the actor's once its 3D loads, so the change has to go there too
            if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(*remoteEntity))
            {
                pWaitingFor3D->ApplyInventoryChange(acMessage);
                if(acMessage.Drop && acMessage.Ground.Token)
                    RuntimeDiagnostics::RecordLazy("drop_waiting_3d",[&]{return fmt::format(
                        "token={} entity={} pending={}",acMessage.Ground.Token,acMessage.ServerId,pWaitingFor3D->PendingDrops.size());});
                return;
            }

            if (const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(*remoteEntity))
                pActor = Cast<Actor>(TESForm::GetById(pFormIdComponent->Id));
        }
        else if (const auto localEntity = OwnershipSystem::AcceptOwnerUpdate(m_world, acMessage.ServerId, acMessage.OwnershipEpoch))
        {
            // Remote interactions with our own actor, e.g. a player looting it, are relayed back to the owner.
            if (const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(*localEntity))
                pActor = Cast<Actor>(TESForm::GetById(pFormIdComponent->Id));
        }

        if (!pActor)
        {
            spdlog::debug("Discarded an inventory update for actor {:X} because epoch {} is no longer current", acMessage.ServerId, acMessage.OwnershipEpoch);
            return;
        }

        ScopedInventoryOverride _;

        if (acMessage.Drop&&acMessage.Ground.Token)
        {
            if (pActor==PlayerCharacter::Get()||pActor->IsDeleted()||!pActor->GetExtension()||!pActor->GetExtension()->IsRemotePlayer()||
                acMessage.Item.Count>=0||acMessage.Item.Count==INT32_MIN) return;
            auto& mods=m_world.GetModSystem();
            const auto& ground=acMessage.Ground;
            auto* cell=pActor->GetParentCellEx();
            auto* space=pActor->GetWorldSpace();
            const uint32_t cellId=mods.GetGameId(ground.Cell);
            const uint32_t worldId=ground.World?mods.GetGameId(ground.World):0;
            auto* base=TESForm::GetById(mods.GetGameId(acMessage.Item.BaseId));
            if (ground.ValidPlacement()&&base&&cell&&cell->IsAttached()&&pActor->GetNiNode()&&
                cell->formID==cellId&&(!ground.World||worldId)&&
                (space?space->formID:0)==worldId&&
                ground.Remaining==static_cast<uint32_t>(-acMessage.Item.Count))
            {
                NiPoint3 position(static_cast<const glm::vec3&>(ground.Position));
                NiPoint3 rotation(glm::vec3(ground.X,ground.Y,ground.Z));
                const auto ticket=m_world.GetRunner().WorldTicket();
                const auto baseForm=base->formID;
                const auto actorForm=pActor->formID;
                const auto before=pActor->GetItemCountInInventory(base);
                const auto handle=pActor->DropOrPickUpObject(acMessage.Item,&position,&rotation);
                if(!m_world.GetRunner().AllowsWorldTicket(ticket)||m_world.IsLoadingSave()||
                   !m_transport.IsOnline()||TESForm::GetById(baseForm)!=base)return;
                if (LiveDropClient::BindRemote(ground,handle,baseForm,ground.Remaining,acMessage.Item)) return;
                const bool current=TESForm::GetById(actorForm)==pActor && !pActor->IsDeleted() &&
                    pActor->GetExtension() && pActor->GetExtension()->IsRemotePlayer();
                const auto after=current?pActor->GetItemCountInInventory(base):-1;
                RuntimeDiagnostics::RecordLazy("drop_bind_failed",[&]{return fmt::format(
                    "token={} count_before={} count_after={} expected={} handle={} current={}",
                    ground.Token,before,after,ground.Remaining,handle,current);});
                // Never repeat a debit, or remove an unrelated remainder after
                // the native drop failed against insufficient replica stock.
                if (handle || before<ground.Remaining || after!=before) return;
            }
            else RuntimeDiagnostics::RecordLazy("drop_placement_unready",[&]{return fmt::format(
                "token={} expected_cell={} actual_cell={} expected_world={} actual_world={} model={} base={}",
                ground.Token,cellId,cell?cell->formID:0,worldId,space?space->formID:0,
                pActor->GetNiNode()!=nullptr,base!=nullptr);});
            pActor->AddOrRemoveItem(acMessage.Item);
        }
        else if (!acMessage.Drop)
            pActor->AddOrRemoveItem(acMessage.Item);
        else
            pActor->DropOrPickUpObject(acMessage.Item,nullptr,nullptr);

        return;
    }

    TESObjectREFR* pObject = Utils::GetByServerId<TESObjectREFR>(acMessage.ServerId);
    if (!pObject || !pObject->baseForm || pObject->IsDeleted()) return;
    if (pObject->baseForm->formType==FormType::Container)
    {
        auto* cell=pObject->GetParentCellEx();
        if (!cell || !cell->IsAttached() || pObject->IsStillLoading()) return;
    }
    ScopedInventoryOverride _;
    pObject->AddOrRemoveItem(acMessage.Item);
}

void InventoryService::OnNotifyEquipmentChanges(const NotifyEquipmentChanges& acMessage) noexcept
{
    const auto entity = OwnershipSystem::AcceptRemoteUpdate(m_world, acMessage.ServerId, acMessage.OwnershipEpoch);
    if (!entity)
    {
        spdlog::debug("Discarded an equipment update for actor {:X} because epoch {} is no longer current", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    // Equipping before the 3D loads would be undone by the spawn request's inventory
    if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(*entity))
    {
        pWaitingFor3D->PendingEquipmentChanges.push_back(acMessage);
        return;
    }

    const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(*entity);
    if (!pFormIdComponent)
        return;

    ApplyEquipmentChange(Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)), acMessage);
}

void InventoryService::ApplyEquipmentChange(Actor* apActor, const NotifyEquipmentChanges& acMessage) noexcept
{
    if (!apActor)
        return;

    auto& modSystem = World::Get().GetModSystem();

    uint32_t itemId = modSystem.GetGameId(acMessage.ItemId);
    TESForm* pItem = TESForm::GetById(itemId);

    if (!pItem)
    {
        spdlog::error("Could not find inventory item {:X}:{:X}", acMessage.ItemId.ModId, acMessage.ItemId.BaseId);
        return;
    }

    uint32_t equipSlotId = modSystem.GetGameId(acMessage.EquipSlotId);
    TESForm* pEquipSlot = TESForm::GetById(equipSlotId);

    uint32_t slotId = 0;
    if (pEquipSlot == DefaultObjectManager::Get().rightEquipSlot)
        slotId = 1;

    auto* pEquipManager = EquipManager::Get();

    if (acMessage.IsSpell)
    {
        if (acMessage.Unequip)
            pEquipManager->UnEquipSpell(apActor, pItem, slotId);
        else
            pEquipManager->EquipSpell(apActor, pItem, slotId);

        return;
    }
    else if (acMessage.IsShout)
    {
        if (acMessage.Unequip)
            pEquipManager->UnEquipShout(apActor, pItem);
        else
            pEquipManager->EquipShout(apActor, pItem);

        return;
    }

    // TODO: ExtraData necessary? probably
    if (acMessage.Unequip)
    {
        pEquipManager->UnEquip(apActor, pItem, nullptr, acMessage.Count, pEquipSlot, false, true, false, false, nullptr);
    }
    else
    {
        // Unequip all armor first, since the game won't auto unequip armor
        Inventory wornArmor{};
        if (pItem->formType == FormType::Armor)
        {
            wornArmor = apActor->GetWornArmor();
            for (const auto& armor : wornArmor.Entries)
            {
                uint32_t armorId = modSystem.GetGameId(armor.BaseId);
                TESForm* pArmor = TESForm::GetById(armorId);
                if (pArmor)
                    pEquipManager->UnEquip(apActor, pArmor, nullptr, 1, pEquipSlot, false, true, false, false, nullptr);
            }
        }

        pEquipManager->Equip(apActor, pItem, nullptr, acMessage.Count, pEquipSlot, false, true, false, false);

        for (const auto& armor : wornArmor.Entries)
        {
            uint32_t armorId = modSystem.GetGameId(armor.BaseId);
            TESForm* pArmor = TESForm::GetById(armorId);
            if (pArmor)
                pEquipManager->Equip(apActor, pArmor, nullptr, 1, pEquipSlot, false, true, false, false);
        }
    }
}

void InventoryService::OnNotifyInventorySnapshot(const NotifyInventorySnapshot& acMessage) noexcept
{
    if (acMessage.CorpseRecovery)
    {
        if (m_world.IsLoadingSave() || !m_transport.IsOnline()) return;
        m_world.ctx().at<ObjectService>().OnSharedCorpseSnapshot(acMessage);
        return;
    }
    const auto entity = OwnershipSystem::AcceptRemoteUpdate(m_world, acMessage.ServerId, acMessage.OwnershipEpoch);
    if (!entity)
    {
        spdlog::debug("Discarded an inventory snapshot for actor {:X} because epoch {} is no longer current", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    ApplyRemoteInventory(m_world, *entity, acMessage.CurrentInventory);
}

void InventoryService::ApplyRemoteInventory(World& aWorld, const entt::entity aEntity, const Inventory& acInventory) noexcept
{
    // The spawn request's inventory is applied once the 3D loads, anything applied before that would be overwritten
    if (auto* pWaitingFor3D = aWorld.try_get<WaitingFor3D>(aEntity))
    {
        pWaitingFor3D->SpawnRequest.InventoryContent = acInventory;
        pWaitingFor3D->PendingEquipmentChanges.clear();
        pWaitingFor3D->PendingDrops.clear();
        return;
    }

    const auto* pFormIdComponent = aWorld.try_get<FormIdComponent>(aEntity);
    Actor* pActor = pFormIdComponent ? Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)) : nullptr;
    if (!pActor || !pActor->GetNiNode())
        return;

    if(!pActor->IsTemporary()&&pActor->IsDead()&&!pActor->GetExtension()->IsPlayer())
    {
        auto& objects=aWorld.ctx().at<ObjectService>();
        if(PendingInventorySave::Has(pActor->formID))objects.RestorePendingCorpse(pActor);
        else objects.ApplySharedCorpseInventory(pActor,acInventory);
        return;
    }
    const Inventory currentInventory = pActor->GetActorInventory();
    if (currentInventory.Entries != acInventory.Entries || currentInventory.CurrentMagicEquipment != acInventory.CurrentMagicEquipment)
        pActor->SetActorInventory(acInventory);
}

void InventoryService::RunWeaponStateUpdates() noexcept
{
    if (!m_transport.IsConnected())
        return;

    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 500ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    auto view = m_world.view<FormIdComponent, LocalComponent>();

    for (auto entity : view)
    {
        const auto& formIdComponent = view.get<FormIdComponent>(entity);
        Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        // Discovery/ownership may outlive the native reference during
        // cell transitions or a leveled actor conform. Unknown is not a
        // new weapon state; leave the last transmitted value untouched.
        if (!pActor || pActor->IsDeleted() || pActor->IsStillLoading()) continue;
        auto& localComponent = view.get<LocalComponent>(entity);

        const bool isWeaponDrawn = pActor->actorState.IsWeaponDrawn();
        if (isWeaponDrawn != localComponent.IsWeaponDrawn)
        {
            DrawWeaponRequest request;
            request.Id = localComponent.Id;
            request.IsWeaponDrawn = isWeaponDrawn;

            if (m_transport.Send(request)) localComponent.IsWeaponDrawn = isWeaponDrawn;
        }
    }
}
