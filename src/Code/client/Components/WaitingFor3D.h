#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Messages/CharacterSpawnRequest.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/NotifyInventoryChanges.h>

struct WaitingFor3D
{
    WaitingFor3D(const CharacterSpawnRequest& aSpawnRequest)
        : SpawnRequest(aSpawnRequest)
    {
    }

    CharacterSpawnRequest SpawnRequest{};
    // Equipment changes relayed before the 3D loaded, replayed after the spawn request's inventory is applied
    Vector<NotifyEquipmentChanges> PendingEquipmentChanges{};

    // Reserve only stock present before the native actor is initialized.
    // The single debit comes from DropObject after SetActorInventory.
    Vector<NotifyInventoryChanges> PendingDrops{};

    void ApplyInventoryChange(const NotifyInventoryChanges& change)
    {
        auto& inventory=SpawnRequest.InventoryContent;
        const auto& ground=change.Ground;
        if(SpawnRequest.IsPlayer && change.Drop && ground.ValidPlacement() &&
           ground.Motion==LiveDropWire::None && ground.Remaining && ground.Remaining<=32767 &&
           change.Item.Count==-static_cast<int32_t>(ground.Remaining))
        {
            int64_t available=0;
            for(const auto& item:inventory.Entries)
                if(item.Count>0 && item.CanBeMerged(change.Item))available+=item.Count;
            for(const auto& pending:PendingDrops)
            {
                if(pending.Ground.Token==ground.Token)return;
                if(pending.Item.CanBeMerged(change.Item))available+=pending.Item.Count;
            }
            if(available>=ground.Remaining && PendingDrops.size()<64)
            {
                PendingDrops.push_back(change);
                return;
            }
        }
        // A conflicting debit cannot be applied against reserved stock.
        if(change.Item.Count<0)
            for(auto it=PendingDrops.begin();it!=PendingDrops.end();)
            {
                if(!it->Item.CanBeMerged(change.Item)){++it;continue;}
                inventory.AddOrRemoveEntry(it->Item);
                it=PendingDrops.erase(it);
            }
        inventory.AddOrRemoveEntry(change.Item);
    }

    bool UpdatePendingDrop(const LiveDropWire& update)
    {
        for(auto it=PendingDrops.begin();it!=PendingDrops.end();++it)
        {
            auto& ground=it->Ground;
            if(ground.Token!=update.Token)continue;
            if(update.Cell!=ground.Cell || update.World!=ground.World)return true;
            if(update.Motion==LiveDropWire::None && update.PreviousRemaining==ground.Remaining &&
               update.Remaining<ground.Remaining)
            {
                auto taken=it->Item;
                taken.Count=-static_cast<int32_t>(ground.Remaining-update.Remaining);
                SpawnRequest.InventoryContent.AddOrRemoveEntry(taken);
                if(!update.Remaining){PendingDrops.erase(it);return true;}
                it->Item.Count=-static_cast<int32_t>(update.Remaining);
                ground.Remaining=update.Remaining;
            }
            if(update.Remaining==ground.Remaining && update.ValidPlacement() &&
               update.Motion<=LiveDropWire::Released)
            {
                ground=update;
                ground.Motion=LiveDropWire::None;
                ground.PreviousRemaining=0;
            }
            return true;
        }
        return false;
    }
};
