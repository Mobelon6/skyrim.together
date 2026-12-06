"""Native event-driven ordinary drop identities and exact-reference retirement."""
from pathlib import Path
import tempfile, subprocess, sys
root=Path(sys.argv[1])
common=(root/"Code/common").resolve()
client=(root/"Code/client/Services/Generic/LiveDropClient.cpp").read_text()
native=client[client.index("namespace LiveDropClient\n"):]

with tempfile.TemporaryDirectory() as work:
    work=Path(work)
    code=work/"test.cpp"
    code.write_text(r'''
#include "LiveDropRegistry.h"
#include "LiveDropHistory.h"
#include "LiveDropEss.h"
#include "Services/LiveDropClient.h"
#include <cassert>
#include <mutex>
#include <climits>
#include <limits>
struct BaseForm {uint32_t formID=17;};
enum class ExtraDataType {Count};
struct ExtraCount{int16_t count=5;};
struct ExtraDataList {
    ExtraCount data; bool present=true;
    ExtraCount* GetByType(ExtraDataType) const {return present?const_cast<ExtraCount*>(&data):nullptr;}
    // Pinned STR counts the extra-data nodes; unrelated metadata can exist.
    uint32_t GetCount() const {return 2;}
};
struct TESTCell {bool attached=true;bool IsAttached() const{return attached;}};
struct TESObjectREFR {
    uint32_t formID=100,handle=30;BaseForm* baseForm{};
    bool deleted=false,disabled=false,skip=false;
    ExtraDataList extra;
    TESTCell cell;
    TESTCell* GetParentCellEx(){return &cell;}
    bool IsTemporary()const{return true;}
    bool IsDeleted()const{return deleted;}
    struct Handle {struct{uint32_t iBits;}handle;};
    Handle GetHandle()const{return {{handle}};}
    static std::map<uint32_t,TESObjectREFR*> refs;
    static TESObjectREFR* GetByHandle(uint32_t h){const auto i=refs.find(h);return i==refs.end()?nullptr:i->second;}
    void SetSkipSaveFlag(bool b){skip=b;}
    void Disable(){disabled=true;}
    void Delete(){deleted=true;}
    ExtraDataList* GetExtraDataList(){return &extra;}
};
std::map<uint32_t,TESObjectREFR*> TESObjectREFR::refs;
struct TESForm {
    static TESObjectREFR* GetById(uint32_t form) {
        for (const auto& entry:TESObjectREFR::refs) if (entry.second->formID==form) return entry.second;
        return nullptr;
    }
};
template<class T> T* Cast(TESObjectREFR* ref) {return ref;}
struct World {
    bool loading=false,online=true;
    static bool Exists(){return true;}
    static World& Get(){static World w;return w;}
    World& GetTransport(){return *this;}
    bool IsOnline(){return online;}
    bool IsLoadingSave(){return loading;}
};
namespace CampaignAccess{bool Automatic(){return true;}}
namespace spdlog{template<class...T>void error(T...){ }template<class...T>void warn(T...){ }template<class...T>void info(T...){ }}
struct ScopedInventoryOverride{ScopedInventoryOverride(){}~ScopedInventoryOverride(){}};
namespace LiveDropClient {
    std::vector<uint32_t> projected;
    TESObjectREFR projection;
    BaseForm projectedBase;
    bool InspectEssOriginal(uint64_t token,TESObjectREFR& ref,LiveDropEss::Original& original) noexcept {
        if (ref.disabled || ref.deleted || ref.skip || !ref.baseForm) return false;
        original={token,ref.formID,static_cast<uint32_t>(ref.extra.data.count),{"skyrim.esm",ref.baseForm->formID},
                  {{"skyrim.esm",42},{},TradeProperties::Values{}.Encode()}};
        return true;
    }
    uint32_t SpawnProjection(const LiveDropHistory::Snapshot& snapshot) noexcept {
        projected.push_back(snapshot.Remaining);
        projection.formID=105;projection.handle=35;projection.baseForm=&projectedBase;
        projection.extra.data.count=static_cast<int16_t>(snapshot.Remaining);
        TESObjectREFR::refs[35]=&projection;
        return 35;
    }
}
'''+native+r'''
int main(int,char** argv){
    using namespace LiveDropRegistry;
    State state;Base key{0,17},other{0,18};
    assert(!state.Drop(0,1,key,5)&&!state.Drop(2,0,key,5));
    assert(state.Drop(11,1,key,5)&&state.Drop(12,2,key,1));
    assert(!state.Drop(11,1,key,5)&&!state.PickUp(11,other,1));
    assert(!state.PickUp(11,key,6)&&state.PickUp(11,key,2)==3);
    assert(state.PickUp(12,key,1)==0&&!state.PickUp(12,key,1));
    assert(!state.Drop(12,1,key,1)&&state.PickUp(11,key,3)==0);
    assert(state.Remaining(11)==0&&state.Remaining(12)==0&&!state.Remaining(99));
    assert(state.Drop(13,1,key,5)&&state.PickUp(13,key,2)==3);
    State simultaneous;
    assert(simultaneous.Drop(20,1,key,5));
    const auto a=simultaneous.ClaimPickup(20,key,3);
    const auto b=simultaneous.ClaimPickup(20,key,4);
    const auto late=simultaneous.ClaimPickup(20,key,1);
    assert(a&&a->Accepted==3&&a->Remaining==2);
    assert(b&&b->Accepted==2&&b->Remaining==0);
    assert(late&&late->Accepted==0&&late->Remaining==0);
    assert(a->Accepted+b->Accepted+late->Accepted==5);
    assert(!simultaneous.ClaimPickup(99,key,1)&&!simultaneous.ClaimPickup(20,other,1));
    assert(!simultaneous.Drop(20,1,key,5));
    assert(simultaneous.VerifyOriginal(20,1,key)==0);
    assert(!simultaneous.VerifyOriginal(20,2,key)&&!simultaneous.VerifyOriginal(20,1,other));
    const auto statuses=state.Reconcile({11,13,99});
    assert(statuses.size()==2&&statuses[0].Token==11&&statuses[0].Remaining==0);
    assert(statuses[1].Token==13&&statuses[1].Remaining==3);
    assert(State{}.Reconcile({11,13}).empty());
    assert(state.Reconcile(std::vector<uint64_t>(MaxRecoveryTokens+1,13)).empty());
    {
        using namespace std::chrono_literals;
        using LiveDropMotion::Phase;
        State motion;
        const Scope room{{0,42},false}, nextRoom{{0,43},false};
        const auto now=std::chrono::steady_clock::time_point{}+10s;
        assert(motion.Drop(51,1,key,2,room));
        assert(!motion.Move(51,1,nextRoom,Phase::Held,now));
        assert(!motion.Move(51,1,room,Phase::Released,now));
        assert(motion.Move(51,1,room,Phase::Held,now));
        assert(!motion.Move(51,1,room,Phase::Held,now+10ms));
        assert(!motion.Move(51,2,room,Phase::Held,now+150ms));
        assert(motion.Move(51,1,room,Phase::Settling,now+200ms));
        assert(motion.Move(51,2,room,Phase::Held,now+250ms));
        assert(!motion.Move(51,1,room,Phase::Released,now+300ms));
        assert(motion.Move(51,2,room,Phase::Released,now+350ms));
        assert(motion.Move(51,1,room,Phase::Held,now+400ms));
        assert(motion.Move(51,2,room,Phase::Held,now+2s));
        assert(motion.ClaimPickup(51,key,2)->Remaining==0);
        assert(!motion.Move(51,2,room,Phase::Held,now+3s));
        LiveDropMotion::Sample sample{Phase::Held,{100,100,100},{0,0,0}};
        assert(sample.Valid() && sample.Near(0,0,0,200) && !sample.Near(0,0,0,150));
        sample.Position[0]=std::numeric_limits<float>::quiet_NaN();
        assert(!sample.Valid());
        const LiveDropMotion::Sample p{Phase::Held,{0,10,20},{0,0,3.10f},100};
        const LiveDropMotion::Sample q{Phase::Released,{30,40,50},{0,0,-3.10f},130};
        const auto half=LiveDropMotion::Blend(p,q,115);
        assert(half.Position[0]==15 && half.Position[2]==35 && half.Rotation[2]>3.1f && half.State==Phase::Held);
        assert(LiveDropMotion::Blend(p,q,150)==q);

    }
    BaseForm base;
    TESObjectREFR local,remote,unrelated;
    local.baseForm=remote.baseForm=unrelated.baseForm=&base;
    remote.formID=101;remote.handle=31;unrelated.formID=102;unrelated.handle=32;
    TESObjectREFR::refs={{30,&local},{31,&remote},{32,&unrelated}};
    // A native reference can be created before the outer inventory debit.
    const auto delayed=LiveDropClient::ObserveLocal(30,17,5,0);
    const auto t=delayed.Token;
    assert(delayed.Drop&&delayed.Count==5&&t&&LiveDropClient::TokenFor(&local)==t&&!local.skip);
    assert(!LiveDropClient::ObserveLocal(30,17,5,0).Count);
    assert(!LiveDropClient::ObserveLocal(32,18,5,0).Count);
    assert(!LiveDropClient::ObserveLocal(32,17,2,0).Count);
    const auto debitOnly=LiveDropClient::ObserveLocal(0,17,3,2);
    assert(debitOnly.Count==2&&!debitOnly.Token&&!debitOnly.Drop);
    assert(!LiveDropClient::ObserveLocal(0,17,3,0).Count);
    assert(!LiveDropClient::ObserveLocal(32,17,3,4).Count);
    const auto mismatch=LiveDropClient::ObserveLocal(32,17,5,2);
    assert(mismatch.Count==2&&!mismatch.Drop&&!mismatch.Token);
    assert(!LiveDropClient::RecordLocal(30,5));
    LiveDropClient::RecordRemote(71,31,5);
    assert(remote.skip&&LiveDropClient::Seen(71)&&LiveDropClient::TokenFor(&remote)==71);
    using StackState=LiveDropClient::StackCheck::State;
    assert(LiveDropClient::InspectStack(31,17,5).Result==StackState::Match);
    assert(LiveDropClient::InspectStack(31,18,5).Result==StackState::WrongBase);
    assert(LiveDropClient::InspectStack(31,17,4).Result==StackState::WrongCount);
    assert(LiveDropClient::InspectStack(0,17,5).Result==StackState::Unavailable);
    assert(LiveDropClient::KnownTokens().size()==2);
    assert(LiveDropClient::KnownOriginalTokens()==std::vector<uint64_t>{t});
    remote.extra.data.count=4; // mismatch: do not mark failed update applied
    LiveDropClient::ApplyPickup(71,3);assert(remote.extra.data.count==4);
    remote.extra.data.count=5;
    LiveDropClient::ApplyPickup(71,3);
    assert(remote.extra.data.count==3&&!remote.deleted&&local.extra.data.count==5);
    LiveDropClient::ApplyPickup(71,4);
    assert(remote.extra.data.count==3);
    LiveDropClient::ApplyPickup(71,0);
    assert(remote.deleted&&remote.disabled&&!local.deleted&&!unrelated.deleted);
    assert(!LiveDropClient::Reference(71)&&LiveDropClient::Reference(t)==&local);
    assert(LiveDropClient::InspectStack(31,17,5).Result==StackState::Unavailable);
    assert(LiveDropClient::KnownTokens().size()==1);
    LiveDropClient::ObservedPickup(t,2);
    local.extra.data.count=3; // actual native pickup already ran
    LiveDropClient::ApplyPickup(t,2);
    assert(local.extra.data.count==2);
    // Reused handle with another reference must not affect that object.
    TESObjectREFR::refs[30]=&unrelated;
    assert(LiveDropClient::KnownOriginalTokens().empty());
    LiveDropClient::ApplyPickup(t,0);
    assert(!unrelated.deleted);
    TESObjectREFR returning;
    returning.formID=104;returning.handle=34;returning.baseForm=&base;
    TESObjectREFR::refs[34]=&returning;
    LiveDropClient::RecordRemote(72,34,5);
    TESObjectREFR::refs.erase(34);
    LiveDropClient::ApplyPickup(72,3);
    LiveDropClient::ApplyPickup(72,0);
    assert(!returning.deleted);
    TESObjectREFR::refs[34]=&returning;
    World::Get().loading=true;
    LiveDropClient::UpdateRecovery(6);
    assert(!returning.deleted);
    World::Get().loading=false;
    LiveDropClient::UpdateRecovery(6);
    assert(returning.deleted&&!unrelated.deleted);
    LiveDropClient::Forget();
    assert(!LiveDropClient::Seen(71)&&LiveDropClient::KnownTokens().empty());

    const LiveDropHistory::Snapshot snapshot{88,2,{"skyrim.esm",17},{"skyrim.esm",42},5,false,
        LiveDropHistory::Placement{{"skyrim.esm",42},{},TradeProperties::Values{}.Encode()}};
    const auto body=snapshot.Encode();
    LiveDropClient::ReceiveSnapshot(88,body,6);
    LiveDropClient::ApplyPickup(88,3);
    LiveDropClient::UpdateRecovery(6);
    assert(LiveDropClient::projected==std::vector<uint32_t>{3});
    assert(LiveDropClient::Seen(88)&&LiveDropClient::Reference(88)->skip);
    LiveDropClient::ReceiveSnapshot(88,body,6);
    LiveDropClient::UpdateRecovery(6);
    assert(LiveDropClient::projected.size()==1);
    auto settled=snapshot;
    settled.Settled=true;
    settled.Ground->Pose[0]=std::bit_cast<uint32_t>(24.f);
    const auto release=std::string(LiveDropHistory::ExistingReferencePrefix)+settled.Encode();
    int relocations=0;
    bool ready=false;
    const auto relocate=[&](const LiveDropHistory::Snapshot& target) {
        assert(target.Token==88 && target.Remaining==3 && target.Settled);
        assert(std::bit_cast<float>(target.Ground->Pose[0])==24.f);
        if (ready) ++relocations;
        return ready;
    };
    auto recover=[&](uint64_t epoch){
        LiveDropClient::nextPickupRetry={};
        LiveDropClient::UpdateRecovery(epoch,relocate);
    };
    const auto originalReference=LiveDropClient::Reference(88);
    LiveDropClient::ReceiveSnapshot(88,release,6);
    recover(6);assert(relocations==0); // the actor's motion renderer still owns this pose
    ready=true;
    recover(6);recover(6);
    assert(relocations==1 && LiveDropClient::Reference(88)==originalReference &&
        LiveDropClient::projected.size()==1);
    LiveDropClient::ReceiveSnapshot(88,release,6);
    recover(7);assert(relocations==1); // different admitted location
    LiveDropClient::ReceiveSnapshot(88,release,7);
    LiveDropClient::ForgetSettledPosition(88); // newer live movement
    recover(7);assert(relocations==1);
    LiveDropClient::ReceiveSnapshot(88,release,7);
    LiveDropClient::ApplyPickup(88,0);
    recover(7);assert(relocations==1 && !LiveDropClient::Reference(88));
    LiveDropClient::Forget();
    LiveDropClient::ReceiveSnapshot(88,release,6);
    recover(6);assert(!LiveDropClient::Seen(88)&&LiveDropClient::projected.size()==1);
    LiveDropClient::Forget();
    LiveDropClient::ReceiveSnapshot(88,body,6);
    LiveDropClient::UpdateRecovery(7);
    assert(!LiveDropClient::Seen(88)&&LiveDropClient::projected.size()==1);
    LiveDropClient::Forget();
    LiveDropClient::ReceiveSnapshot(88,body,8);
    LiveDropClient::ApplyPickup(88,0);
    LiveDropClient::ReceiveSnapshot(88,body,8);
    LiveDropClient::UpdateRecovery(8);
    assert(!LiveDropClient::Reference(88)&&LiveDropClient::projected.size()==1);
    LiveDropClient::Forget();
    LiveDropClient::ReceiveSnapshot(88,body,9);
    LiveDropClient::ForgetPendingProjections();
    LiveDropClient::UpdateRecovery(9);
    assert(!LiveDropClient::Seen(88)&&LiveDropClient::projected.size()==1);
    unrelated.extra.present=false;
    const auto single=LiveDropClient::ObserveLocal(32,17,1,1);
    assert(single.Count==1&&single.Drop&&single.Token);
    assert(LiveDropClient::InspectStack(32,17,1).Result==LiveDropClient::StackCheck::State::Match);
    unrelated.extra.present=true;unrelated.extra.data.count=0;
    assert(LiveDropClient::InspectStack(32,17,1).Result==LiveDropClient::StackCheck::State::WrongCount);
    World::Get().online=false;
    assert(!LiveDropClient::RecordLocal(32,1));

    LiveDropClient::Forget();
    World::Get().online=true;
    TESObjectREFR saved,loaded;
    saved.formID=0xff000123;saved.handle=67;saved.baseForm=&base;
    TESObjectREFR::refs={{67,&saved}};
    const auto originalToken=LiveDropClient::RecordLocal(67,5);
    auto evidence=LiveDropClient::CaptureEssOriginals();
    assert(originalToken&&evidence.size()==1&&evidence[0].Token==originalToken);
    CampaignCheckpoint::Record checkpoint;
    checkpoint.Save={71,5,{0,99}};checkpoint.Observed=checkpoint.Save.Applied;
    checkpoint.Digest=std::string(64,'a');checkpoint.Cell={"skyrim.esm",42};
    assert(checkpoint.Valid());
    const std::filesystem::path root=argv[1];
    LiveDropClient::StoreEssOriginals(root,checkpoint,evidence);
    assert(LiveDropEss::Read(root,checkpoint.Save,checkpoint.Digest).size()==1);
    auto different=checkpoint;
    different.Digest=std::string(64,'b');
    auto differentCharacter=checkpoint.Save;
    differentCharacter.Character=8;
    auto differentStamp=checkpoint.Save;
    differentStamp.Applied.Tag=100;
    assert(LiveDropEss::Read(root,differentCharacter,checkpoint.Digest).empty());
    assert(LiveDropEss::Read(root,differentStamp,checkpoint.Digest).empty());
    const auto interruptedDigest=std::string(64,'c');
    const auto interrupted=LiveDropEss::Directory(root,checkpoint.Save,interruptedDigest);
    assert(QuestJournalDisk::Store(interrupted,checkpoint.Save.Character,2,evidence.front().Encode()));
    assert(LiveDropEss::Read(root,checkpoint.Save,interruptedDigest).empty());
    assert(QuestJournalDisk::Store(interrupted,checkpoint.Save.Character,1,LiveDropEss::Prefix(checkpoint.Save)+"2"));
    assert(LiveDropEss::Read(root,checkpoint.Save,interruptedDigest).empty());
    saved.extra.data.count=4;
    LiveDropClient::StoreEssOriginals(root,different,evidence);
    assert(LiveDropEss::Read(root,checkpoint.Save,different.Digest).empty());

    LiveDropClient::Forget();
    loaded=saved;loaded.handle=68;loaded.extra.data.count=5;
    TESObjectREFR::refs={{68,&loaded}};
    assert(LiveDropClient::PrepareLoadedOriginals(root,checkpoint.Save,different.Digest));
    assert(!LiveDropClient::Seen(originalToken));
    LiveDropClient::Forget();
    assert(LiveDropClient::PrepareLoadedOriginals(root,checkpoint.Save,checkpoint.Digest));
    assert(LiveDropClient::Reference(originalToken)==&loaded&&!loaded.skip);
    assert(LiveDropClient::KnownOriginalTokens()==std::vector<uint64_t>{originalToken});
    assert(!LiveDropClient::PendingOriginalProof());

    LiveDropClient::Forget();
    TESObjectREFR::refs.clear();
    assert(LiveDropClient::PrepareLoadedOriginals(root,checkpoint.Save,checkpoint.Digest));
    assert(!LiveDropClient::Seen(originalToken));
    loaded.extra.data.count=4;
    TESObjectREFR::refs[68]=&loaded;
    LiveDropClient::UpdateRecovery(9);
    assert(!LiveDropClient::Seen(originalToken));
    loaded.extra.data.count=5;
    LiveDropClient::nextPickupRetry={}; // advance the mock update without sleeping
    LiveDropClient::UpdateRecovery(9);
    assert(!LiveDropClient::Seen(originalToken)); // a contradicted locator cannot become valid by matching later

    LiveDropClient::Forget();
    loaded.cell.attached=false;
    assert(LiveDropClient::PrepareLoadedOriginals(root,checkpoint.Save,checkpoint.Digest));
    assert(!LiveDropClient::Seen(originalToken));
    loaded.cell.attached=true;
    LiveDropClient::UpdateRecovery(9);
    assert(LiveDropClient::PendingOriginalProof()->Token==originalToken);
    assert(LiveDropClient::PendingOriginalProof()->Base==17);
    LiveDropClient::ApplyPickup(originalToken,2);
    assert(loaded.extra.data.count==2&&!saved.deleted);
    LiveDropClient::MarkOriginalProofSent(originalToken);
    assert(!LiveDropClient::PendingOriginalProof());
}
''')
    exe=work/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I"+str(common),"-I"+str(root/"Code/client"),
                    str(code),str(common/"QuestJournalDisk.cpp"),str(common/"CampaignIdentity.cpp"),str(common/"CampaignJournal.cpp"),
                    "-o",str(exe)],check=True)
    subprocess.run([str(exe),str(work)],check=True)

trade=(root/"Code/client/Services/Generic/PartyTrade.cpp").read_text()
gate=trade[trade.index("bool HomePlacementClient::InterceptDrop("):trade.index("void HomePlacementClient::Update(")]
assert "if (!from||from->formID!=0x14||!Scoped(from)) return false;" in gate
assert "OrdinaryPlacementCell(" not in gate and "WorldPlacements(" not in gate
# Old durable stacks must still be projected and collectable.
assert "CampaignAccess::WorldPlacements(displayCampaign,*ordinary)" in trade
assert "CampaignAccess::WorldPlacements(id->Save.Campaign,*ordinary)" in trade
inventory=(root/"Code/client/Services/Generic/InventoryService.cpp").read_text()
assert "request.DropToken=acEvent.DropToken;" in inventory
assert inventory.index("LiveDropClient::ApplyPickup(acMessage.DropToken") < inventory.index("if (acMessage.OwnershipEpoch != 0)", inventory.index("void InventoryService::OnNotifyInventoryChanges"))
server=(root/"Code/server/Services/InventoryService.cpp").read_text()
assert "liveDrops.Drop(" in server and "liveDrops.ClaimPickup(" in server
assert server.index("pickup=liveDrops.ClaimPickup(")<server.index("inventoryComponent.Content.AddOrRemoveEntry(appliedItem);")
assert "appliedItem.Count=static_cast<int32_t>(pickup->Accepted);" in server
assert "correction.Item.Count=-excess;" in server and "acMessage.pPlayer->Send(correction);" in server
assert "notify.DropRemaining=pickup->Remaining;" in server
assert "pActor!=PlayerCharacter::Get()||acMessage.Item.Count==INT32_MIN" in inventory
assert "STM ordinary pickup correction incomplete" in inventory
assert "SendToPlayers(notify,acMessage.GetSender())" in server
print("PASS native live drop identity, partial/full pickup, exact ref, no ordinary journal gate (mock engine)")

assert server.index("liveDrops.Remaining(message.DropToken)||dropSnapshots.contains(message.DropToken)") < server.index("inventoryComponent.Content.AddOrRemoveEntry(appliedItem);")
assert inventory.index("LiveDropClient::Seen(acMessage.DropToken)) return;") < inventory.index("if (acMessage.OwnershipEpoch != 0)", inventory.index("void InventoryService::OnNotifyInventoryChanges"))
assert 'BUILD_COMMIT "-stm-auto6"' in (root/"Code/server/GameServer.cpp").read_text()
assert 'BUILD_COMMIT "-stm-auto6"' in (root/"Code/client/Services/Generic/TransportService.cpp").read_text()
print("PASS drop repeat guards, partial update retry and protocol version")

auth=(root/"Code/client/Services/Generic/QuestJournal.cpp").read_text()
assert "request.DropTokens=LiveDropClient::KnownTokens();" in auth
assert "LiveDropClient::ApplyPickup(status.Token,status.Remaining);" in auth
game=(root/"Code/server/GameServer.cpp").read_text()
assert "InventoryService::ReconcileLiveDrops(*m_pWorld,*pPlayer," in game
assert "acRequest->DropTokens,acRequest->DropOriginalTokens);" in game
assert "if (acRequest->CampaignSave.Campaign==campaign->Campaign &&" in game
assert 'serverResponse.HistoryAvailable=CampaignAccess::Authority().State()==CampaignReplication::Link::Mode::Ready;' in game
assert 'if (!bEnableItemDrops || !CampaignAccess::Authority().Automatic()) return;' in server
assert 'if (!automatic || !ownPlayer) return;' in server
assert 'if (!link.Automatic() || !link.Campaign || link.Campaign == dropCampaign) return;' in server
print("PASS same-world reconnect known-token reconciliation and live-only drop routes (mock engine/static wiring)")
save=(root/"Code/client/Games/SaveLoad.cpp").read_text()
assert save.index("write->Originals=LiveDropClient::CaptureEssOriginals();") < save.index("realSaveWorld(manager,data);")
assert "if (queued) LiveDropClient::StoreEssOriginals(" in save
assert "LiveDropClient::PrepareLoadedOriginals(runtimeRoot,stamp,LoadedDigest())" in auth
assert server.index("liveDrops.VerifyOriginal(message.DropToken") < server.index("inventoryComponent.Content.AddOrRemoveEntry(appliedItem);")
assert "status.DropRemaining=*remaining;" in server
assert "LiveDropClient::MarkOriginalProofSent(proof->Token)" in inventory
print("PASS exact ESS originals: wrong save/stamp, changed count, new native handle, delayed cell attachment, proof without debit")

for p in ("Actor.cpp","TESObjectREFR.cpp"):
    source=(root/"Code/client/Games/Skyrim"/p).read_text()
    assert "LiveDropClient::ObserveLocal(" in source
    assert "change.DropToken=observed.Token;" in source
print("PASS shared native drop observation: physical stack with deferred debit, failed action, invalid base and count, repeat observation")

assert 'LiveDropClient::InspectStack(handle,base,expected)' in inventory
assert 'STM drop check:' in inventory and 'STM pickup authority:' in server
print('PASS read-only native postcondition checks: exact base/count, mismatched and unavailable reference')
assert "node->worldPosition" in inventory and "node->worldRotation" in inventory
assert "ref->MoveTo(target" in inventory and "GrabbedHandle(*player)==ref->GetHandle()" in inventory
assert "track.Clock.AddSample(receive, sample.Tick)" in inventory
assert "LiveDropMotion::Blend" in inventory and "RenderDropMotion();" in inventory
assert "notify.Motion.Tick=GameServer::Get()->GetTick();" in server
assert server.index("liveDrops.Move(message.DropToken") < server.index("inventoryComponent.Content.AddOrRemoveEntry(appliedItem);")
print("PASS live drop motion authority: proximity, holder, release/takeover, rate, exact scope and pickup tombstone")

history_test = r'''
#include "CampaignJournal.h"
#include "LiveDropHistory.h"
#include "LiveDropRegistry.h"
#include "QuestRecoveryWitness.h"
#include <cassert>

int main(int, char** argv) {
    using CampaignJournal::Result;
    using LiveDropHistory::Snapshot;
    const Snapshot dropped{51,17,{"skyrim.esm",22},{"update.esm",42},5,true,{}};
    auto partial = dropped;
    partial.Remaining = 2;
    auto picked = dropped;
    picked.Remaining = 0;
    auto distinct = dropped;
    distinct.Token = 76;
    distinct.Ground=LiveDropHistory::Placement{{"update.esm",88},{},TradeProperties::Values{}.Encode()};
    {
        CampaignJournal::Journal journal;
        assert(journal.Open(argv[1],1,"profile",true));
        const auto append = [&](const char* id, const Snapshot& snapshot) {
            CampaignJournal::Operation op{id,std::string(LiveDropHistory::Kind),snapshot.Encode()};
            assert(journal.AppendDeferred(journal.Current(),op)==Result::Accepted);
            assert(QuestRecoveryWitness::Advance("unchanged",op,[](auto){return std::string("changed");})=="unchanged");
        };
        append("drop-1",dropped);
        append("drop-2",partial);
        append("drop-3",distinct);
        assert(journal.FlushPending());
    }
    const auto load = [&](CampaignJournal::Journal& journal) {
        assert(journal.Open(argv[1],1,"profile",false));
        std::map<uint64_t,Snapshot> stacks;
        for (const auto& operation : journal.Operations()) {
            assert(operation.Kind==LiveDropHistory::Kind);
            const auto snapshot=LiveDropHistory::Decode(operation.Payload);
            assert(snapshot&&LiveDropHistory::Apply(stacks,*snapshot));
        }
        return stacks;
    };
    {
        CampaignJournal::Journal restart;
        auto stacks=load(restart);
        assert(stacks[51].Remaining==2&&stacks[76].Remaining==5);
        assert(stacks[51].Item.Plugin=="skyrim.esm"&&stacks[51].Exterior);
        assert(!stacks[51].Ground&&stacks[76].Ground->Cell.Local==88);
        auto release=distinct;
        release.Ground->Cell.Local=90;
        release.Settled=true;
        assert(restart.AppendDeferred(restart.Current(),{"move-1",std::string(LiveDropHistory::Kind),release.Encode()})==Result::Accepted);
        assert(!LiveDropHistory::Apply(stacks,dropped)); // a stale snapshot cannot replenish a stack
        auto conflict=partial;
        conflict.Creator=33;
        assert(!LiveDropHistory::Apply(stacks,conflict));
        assert(restart.AppendDeferred(restart.Current(),{"drop-4",std::string(LiveDropHistory::Kind),picked.Encode()})==Result::Accepted);
        assert(restart.FlushPending());
    }
    CampaignJournal::Journal restart;
    auto stacks=load(restart);
    assert(stacks[51].Remaining==0&&stacks[76].Remaining==5);
    assert(stacks[76].Ground->Cell.Local==90&&stacks[76].Settled);
    assert(LiveDropHistory::Apply(stacks,distinct)&&stacks[76].Ground->Cell.Local==90&&stacks[76].Settled);
    assert(!LiveDropHistory::Decode(dropped.Encode()+"-released"));
    LiveDropRegistry::State state;
    // The restarted server need not assign the old numeric plugin slots.
    const LiveDropRegistry::Base key{8,22};
    assert(state.Restore(51,stacks[51].Creator,key,stacks[51].Remaining,{{5,42},true}));
    assert(state.Restore(76,stacks[76].Creator,key,stacks[76].Remaining,{{5,42},true}));
    assert(!state.CreatorPlayer(76));
    state.ConfirmCreator(76,18,3);
    assert(!state.CreatorPlayer(76));
    state.ConfirmCreator(76,17,4);
    assert(state.CreatorPlayer(76)==4);
    assert(state.Reconcile({51,76,88})==(std::vector<LiveDropRegistry::Status>{{51,0},{76,5}}));
    assert(!state.Drop(51,17,key,5)&&state.ClaimPickup(51,key,5)->Accepted==0);
    assert(state.ClaimPickup(76,key,3)->Remaining==2);
    assert(!LiveDropHistory::Decode("1 2 - - 0 0")&&!LiveDropHistory::Decode(dropped.Encode()+" 1"));
}
'''
with tempfile.TemporaryDirectory() as work:
    exe=Path(work,"drop-history")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I"+str(common),
                    str(common/"CampaignJournal.cpp"),str(common/"QuestJournalDisk.cpp"),
                    "-x","c++","-","-o",str(exe)],input=history_test,text=True,check=True)
    subprocess.run([str(exe),work],check=True)
assert server.index("SendToPlayersInRange(notify, cOrigin") < server.index("RecordDrop(m_world, *acMessage.pPlayer, notify.DropToken")
print("PASS real deferred journal: restart, partial and consumed stacks, stale records, remapped slots and quest witness isolation")
send_snapshot=server[server.index("void SendDropSnapshot("):server.index("void RestoreDrop(")]
route_test=r'''
#include "LiveDropHistory.h"
#include "LiveDropMotion.h"
#include <cassert>
#include <chrono>
#include <optional>
#include <vector>
struct GameId {uint32_t ModId{},BaseId{};explicit operator bool() const{return BaseId!=0;}bool operator==(const GameId&)const=default;};
struct PresenceCell {GameId Cell,WorldSpaceId;int CenterCoords{};bool HasExteriorEstate()const{return false;}};
struct NotifyInventoryChanges {uint64_t DropToken{},DropLocationEpoch{};std::string DropSnapshot;};
struct Player {
    uint64_t Character{},Epoch=7;
    PresenceCell Presence{{0,42},{}};
    std::vector<NotifyInventoryChanges> Notices;
    const auto& GetCellComponent()const{return Presence;}
    uint64_t LocationEpoch()const{return Epoch;}
    void Send(const NotifyInventoryChanges& notice){Notices.push_back(notice);}
};
struct ModsComponent {};
struct World {
    Player* creator{};
    World& GetPlayerManager(){return *this;}
    Player* GetById(uint32_t id){return id==3?creator:nullptr;}
    World& ctx(){return *this;}
    template<class T>T at(){return {};}
};
namespace CampaignAccess {uint64_t Character(const Player& player){return player.Character;}}
struct LiveDrops {
    bool moving=false;
    uint32_t CreatorPlayer(uint64_t)const{return 3;}
    bool IsMoving(uint64_t,std::chrono::steady_clock::time_point)const{return moving;}
} liveDrops;
struct RuntimeForm {uint32_t Mod,Form;};
std::optional<RuntimeForm> RuntimeDropForm(const ModsComponent&,const TradeProperties::FormKey& key){return RuntimeForm{0,key.Local};}
LiveDropMotion::Sample GroundPose(const LiveDropHistory::Placement&){return {};}
struct GridCellCoords {
    static int CalculateGridCellCoords(float,float){return 0;}
    static bool IsCellInGridCell(int,int,bool){return true;}
};
'''+send_snapshot+r'''
int main(){
    Player author;author.Character=2;
    Player guest;guest.Character=4;
    World world{&author};
    LiveDropHistory::Snapshot snapshot{88,2,{"skyrim.esm",17},{"skyrim.esm",42},5,false,
        LiveDropHistory::Placement{{"skyrim.esm",42},{},TradeProperties::Values{}.Encode()}};
    const auto send=[&](Player& to){SendDropSnapshot(world,to,to.Character,snapshot,{});};
    send(author);send(guest);
    assert(author.Notices.empty()&&guest.Notices.size()==1&&guest.Notices.back().DropSnapshot==snapshot.Encode());
    snapshot.Settled=true;
    send(author);
    assert(author.Notices.size()==1&&author.Notices.back().DropLocationEpoch==7);
    assert(author.Notices.back().DropSnapshot==std::string(LiveDropHistory::ExistingReferencePrefix)+snapshot.Encode());
    world.creator=nullptr;send(guest);
    assert(guest.Notices.size()==2&&guest.Notices.back().DropSnapshot.starts_with(LiveDropHistory::ExistingReferencePrefix));
    guest.Presence.Cell={0,43};send(guest);
    guest.Presence.Cell={0,42};liveDrops.moving=true;send(guest);
    snapshot.Remaining=0;liveDrops.moving=false;send(guest);
    assert(guest.Notices.size()==2);
}
'''
with tempfile.TemporaryDirectory() as work:
    exe=Path(work,"drop-route")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I"+str(common),
                    "-x","c++","-","-o",str(exe)],input=route_test,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS verified release routes to existing references without original proof and stays in the admitted area")
party_trade=(root/"Code/client/Services/Generic/PartyTrade.cpp").read_text()
assert "OrdinaryPlacementCell(&ref,release)" in party_trade
assert "CalculateGridCellCoords(release->Position[0],release->Position[1])" in party_trade
assert "GetCellFromCoordinates(coords.X,coords.Y,world,false)" in party_trade
assert inventory.index("if (!acMessage.DropSnapshot.empty())") < inventory.index("if (acMessage.OwnershipEpoch != 0)")
assert "acMessage.DropLocationEpoch==m_transport.GetLocationEpoch()" in inventory
assert "character==snapshot.Creator" in server
assert "CampaignAccess::Character(*creator)!=snapshot.Creator" in server
assert "notice.DropLocationEpoch=player.LocationEpoch();" in server
assert "it->second.Settled=true;" in server
assert "if (existingOnly) encoded.insert(0,LiveDropHistory::ExistingReferencePrefix);" in server
assert "ReadSettledMotion(snapshot,pose) && ApplyDropMotion(snapshot.Token,pose)" in inventory
assert "m_movingDrop==snapshot.Token || m_dropPlayback.contains(snapshot.Token)" in inventory
assert "InventoryService::SendLiveDrops(m_world,*pPlayer)" in (root/"Code/server/Services/PlayerService.cpp").read_text()
for message in ("AuthenticationRequest", "AuthenticationResponse"):
    assert (root/f"Code/encoding/Messages/{message}.cpp").read_text().count('ends_with("-stm-auto6")')==2
print("PASS late projection: independent inventory path, stale location, partial/full pickup, reconnect and duplicate delivery")

mod_manager=(root/"Code/client/Games/ModManager.cpp").read_text()
spawn_object=mod_manager[mod_manager.index("uint32_t ModManager::SpawnObject("):mod_manager.index("Mod* ModManager::GetByName(")]
spawn_test=r'''
#include <cassert>
#include <cstdint>
#include <utility>
struct NiPoint3 {};
struct TESWorldSpace {};
struct TESObjectCELL { TESWorldSpace* worldspace{}; };
struct TESForm {};
struct Actor {};
struct ModManager { uint32_t SpawnObject(NiPoint3&,NiPoint3&,TESObjectCELL*,TESForm*) noexcept; };
namespace TiltedPhoques {
    template<class F,class... Args> void ThisCall(F function,Args&&... args) {function(std::forward<Args>(args)...);}
}
void Observe(ModManager*,uint32_t& result,TESForm*,NiPoint3*,NiPoint3*,TESObjectCELL* cell,TESWorldSpace* space,
             Actor*,uintptr_t,uintptr_t linkedRoom,char,char) {
    assert(cell->worldspace==space);
    assert(*reinterpret_cast<const uint32_t*>(linkedRoom)==0);
    result=space?17:18;
}
auto* RealSpawnNewREFR=&Observe;
'''+spawn_object+r'''
int main() {
    ModManager mods;
    TESForm base;
    TESWorldSpace space;
    TESObjectCELL exterior{&space},interior;
    NiPoint3 position,rotation;
    assert(mods.SpawnObject(position,rotation,&exterior,&base)==17);
    assert(mods.SpawnObject(position,rotation,&interior,&base)==18);
    assert(!mods.SpawnObject(position,rotation,nullptr,&base));
}
'''
with tempfile.TemporaryDirectory() as work:
    exe=Path(work,"spawn-worldspace")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-x","c++","-","-o",str(exe)],
                   input=spawn_test,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native loose object creation receives the verified exterior worldspace or the interior cell")
