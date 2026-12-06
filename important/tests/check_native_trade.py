"""Check the generated plugin IDs and the actual native trade wiring without loading Skyrim."""
from pathlib import Path
import struct,sys
root=Path(sys.argv[1])
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"required/tools"))
from build_trade_plugin import make
def walk(data,start=0,end=None):
    end=len(data) if end is None else end
    while start<end:
        tag,size,flags,form=struct.unpack_from("<4sIII",data,start)
        if tag==b"GRUP":
            assert size>=24 and start+size<=end
            yield tag,0,0,b""
            yield from walk(data,start+24,start+size)
            start+=size
        else:
            assert start+24+size<=end
            yield tag,flags,form,data[start+24:start+24+size]
            start+=24+size
    assert start==end
data=make()
records=list(walk(data))
assert records[0][0]==b"TES4"
assert struct.unpack_from("<I",records[0][3],10)[0]==len(records)-1
forms={f:(t,flags,body) for t,flags,f,body in records if f}
assert set(forms)==set(range(0x01000800,0x01000836))
assert forms[0x01000835][0]==b'GLOB' and b'STRConstructionMaterialCursor\x00' in forms[0x01000835][2]
assert all(forms[i][0]==b"GLOB" for i in range(0x01000833,0x01000835))
assert all(forms[i][0]==b"GLOB" for i in range(0x01000813,0x01000833))
assert all(forms[i][0]==b"GLOB" for i in range(0x01000800,0x01000810))
assert forms[0x01000810][0]==b"CONT"
assert forms[0x01000811][0]==b"CELL"
assert forms[0x01000812][0:2]==(b"REFR",0x400)
assert b"NAME\x04\x00"+struct.pack("<I",0x01000810) in forms[0x01000812][2]
client=(root/"Code/client/Services/Generic/PartyTrade.cpp").read_text()
ref=(root/"Code/client/Games/Skyrim/TESObjectREFR.cpp").read_text()
obj=(root/"Code/client/Services/Generic/ObjectService.cpp").read_text()
server=(root/"Code/server/Services/PartyTrade.cpp").read_text()
assert "NativeTrade::BlockRemove(apThis,apMoveToRef" in ref
assert "NativeTrade::BlockAdd(apThis,apOldOwner)" in ref
assert "NativeTrade::IsProxy(apObject)" in obj
assert "GuardPlayerRemove" in client and "GuardPlayerAdd" in client
assert "stockRemaining=e.Count" in client and "++reset.Count" in server
assert "nativeToken.store(0)" in client
assert "p->AddOrRemoveItem(item,true);" in client
assert "ScopedInventoryOverride guard;p->AddOrRemoveItem" not in client
assert "shadowCleanupPending=!ClearShadow()" in client
assert "object->RemoveItem(form,count,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr)" in client
assert client.index("MaintainShadow();")<client.index("if (receiptFailure || !m_transport.IsOnline()",client.index("void OverlayService::UpdateTrade("))
assert "if (!e.BeforePlusOne || e.BeforePlusOne>0x80000000u)" in server
assert "open(object,0)" in client
assert 'if (tradeOpen && NativeEnabled())' not in client
assert 'if (tradeOpen)\n        {\n            if (m_pOverlay) m_pOverlay->ExecuteAsync("hideTrade")' in client
assert 'if (session && !nativeRequested && !tradeOpen && dirty && m_pOverlay)' in client
assert 'SubmitTransfer(m_world,w,{id,{}},count,action==3)' not in client
assert b"FULL" in forms[0x01000810][2] and "Обмен".encode("utf-8")+b"\x00" in forms[0x01000810][2]
assert 'Send(p,{TradeOp::Open,peer.GetId(),e.Session' in server
assert 'Send(peer,{TradeOp::Open,id,e.Session' in server
assert 'ledger.HasOutstanding(user) || ledger.HasOutstanding(Name(*other))' in server
assert 'if (!ActiveAccount(user))' in server and 'ledger.NextRefund(user)' in server
assert 'std::strcmp(name,"TakeAllItems")==0' in client
assert 'Address<void*>(215061)' in client and 'table[1]' in client
assert 'if (!token && !NativeMenuOpen())' in client
assert 'previousTakeAll(args)' in client
assert 'nativeIntents.push_back({item,static_cast<uint32_t>(count),true})' in client
assert 'nativeIntents.push_back({{id,selected->Variant},static_cast<uint32_t>(count),source})' in client
assert 'object.RemoveItem(form,chunk,ITEM_REMOVE_REASON::kRemove,current->First,nullptr)' in client
assert 'ChangeVariant(*p,key,count)' in client
assert 'PropertyForm<EnchantmentItem>(value->Enchant)' in client
assert 'list->SetEnchantmentData(enchant' in client and 'list->SetPoison(poison,value->PoisonCount)' in client
assert 'object.GetItemCountInInventory(form)==totalBefore+delta' in client
assert 'name->iOwnerInstance!=-1 || name->usCustomNameLength' in client
assert 'name->iOwnerInstance==-2' in client
assert 'base+0x01771390' in client and 'base+0x00184230' in client
assert 'api->Set(data,name.c_str())' in client
assert 'SetCustomName(*list,value->Name)' in client
assert 'effect->Condition.pHead' in client
assert 'EnchantmentItem::Create(data)' in client
assert 'restored->Encode()==value.Encode()' in client
assert '!RecreateEnchant(*properties->Created)' in client
assert 'name.usCustomNameLength>TradeProperties::MaxNameBytes' in client
assert 'case OwnershipType:' in client
assert 'owner->formID!=7' in client and 'static_cast<FormType>(0x0B)' in client
assert '0x01770830' in client and 'SetTradeOwner(*list,value->Owner)' in client
assert 'PropertyOwner(value.Owner) && ResolveOwnershipTable()' in client
assert 'UnambiguousBase(player,key.first)' in client and 'entry->data' in client
assert 'UnownedProxy(*object)' in client and 'Address<GetOwner>(20194)' in client
assert 'ReceiptCount(m_world,*p,key,true)' in client
assert 'return total-special;' in client
assert 'r.variant==variant' in (root/'Code/common/TradeLedger.h').read_text()
assert '!nativeAwaiting' in client
assert 'const auto chunk=std::min(intent.Count,9999u)' in client
assert 'nativeAwaiting=false;nativeReceiptDeadline={};' in client
assert 'ResetNativeIntents();takeAllRegistered=false;' in client
assert 'std::min<int64_t>(count,INT32_MAX)' in server
print("PASS stable display ESP IDs and native trade integration assertions (not runtime ABI)")

# Rescue must use the same guarded native transfer path; no CEF quantity dialog.
assert 'GuardRescueRows()' in client and 'RescueFilterFlag' in client
assert 'TradeOp::RescueOpen' in client and 'TradeOp::RescueTake' in client
assert 'ApplyRescueNative' in client and 'table[0x10F]' in client
assert 'RescueMenuToken' not in client and 'RestoreAmount' not in client

# The explicit rejection of a noncommitted RescueTake retires only that
# outstanding offer; a committed receipt still follows the receipt path.
assert 'Send(p,{TradeOp::Error,0,e.Session,e.Cursor,0,uuid});' in server
assert 'e.Session==rescueReceipt.Session&&e.Cursor==w.Cursor()' in client
assert 'rescueReceipt.Cursor==w.Cursor()+1' in client


# Compile the actual U receipt branch with a simulated VM and a saved cursor.
# This checks settlement, not the native DrinkPotion ABI or Skyrim effects.
import subprocess,tempfile
u_start=client.index("        if(e.Session)\n",client.index("    if (e.Op==TradeOp::Receipt)\n"))
u_end=client.index("        auto* mod=ModManager::Get()->GetByName(e.Text.c_str());\n        if (!mod",u_start)
u_branch=client[u_start:u_end]
harness=r'''
#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>
#include <chrono>
struct PlayerService {
 uint32_t fall=37; int observed=0;
 uint32_t LocalFallenToken(){return fall;}
 void ObserveRescuePotion(){++observed;}
};
struct World {PlayerService life;World& ctx(){return *this;}template<class T>T& at(){return life;}} m_world;
struct ActorState {bool down=true;bool IsBleedingOut(){return down;}};
struct ActorValueInfo {static constexpr int kHealth=0;};
struct Player {
    ActorState actorState;
    bool recoveryBlocked=false;
    float GetActorValue(int){return 0.f;}
    void SetNoBleedoutRecovery(bool blocked){recoveryBlocked=blocked;}
} player;
struct ModManager {
 bool loaded=true;static ModManager* Get(){static ModManager m;return &m;}
 ModManager* GetByName(const char*){return loaded?this:nullptr;}
 bool IsLoaded(){return loaded;}uint32_t GetFormId(uint32_t id){return id;}
};
namespace CampaignAccess {
 struct LinkMode{enum Type{Disabled,Ready};};
 bool valid=true;
 LinkMode::Type Mode(){return LinkMode::Ready;}
 bool ConfirmReceipt(World&,uint64_t,uint64_t,uint32_t,uint32_t,std::string_view,uint32_t,int,int64_t,std::string_view,uint32_t){return valid;}
}
using Mode=CampaignAccess::LinkMode;
struct RescueReceipt {uint64_t Stream{};uint32_t Cursor{},Fall{},Item{},Count{};int64_t Before{};uint32_t Session{};} rescueReceipt;
struct Wallet {uint32_t cursor{};bool writable=true;uint64_t Stream(){return 7;}uint32_t Cursor(){return cursor;}bool Write(uint64_t,uint32_t c){if(!writable)return false;cursor=c;return true;}};
struct Event {uint64_t Stream=7;uint32_t Cursor=1,Session=37,Count=2,BeforePlusOne=1;struct {uint32_t BaseId=321;} Item;std::string Text="Skyrim.esm",Variant;};
bool receiptFailure{},receiptFailureCampaign{},walletReady=true;
std::chrono::steady_clock::time_point pollAt{};
int attempts{},warnings{},clears{};bool nativeOK=true;
bool ApplyRescueNative(World&,Player&,uint32_t,uint32_t,int64_t){++attempts;assert(!rescueReceipt.Fall);return nativeOK;}
void ClearTrade(){++clears;rescueReceipt={};}
namespace Utils {void ShowHudMessage(const char*){}}
struct Transport {uint32_t GetLocalPlayerId(){return 2;}} m_transport;
namespace spdlog {
template<class...T>void warn(const char*,T...){++warnings;}
template<class...T>void info(const char*,T...){}
}
void deliver(const Event& e,Wallet& w){
 if(receiptFailure||e.Cursor!=w.Cursor()+1)return;
 auto* p=&player;const int count=int(e.Count);const int64_t checkpoint=int64_t(e.BeforePlusOne)-1;
'''+u_branch+r'''
 assert(false); // not an ordinary inventory receipt
}
void offer(uint32_t cursor){rescueReceipt={7,cursor,37,321,2,0,42};}
int main(){
 Wallet w;Event e;offer(1);
 CampaignAccess::valid=false;deliver(e,w);assert(!attempts&&!w.Cursor()&&rescueReceipt.Fall);
 CampaignAccess::valid=true;deliver(e,w);
 assert(attempts==1&&m_world.life.observed==1&&w.Cursor()==1&&!receiptFailure&&!rescueReceipt.Fall);
 deliver(e,w);assert(attempts==1);
 // Lost volatile authorization: committed consumption settles, no effect.
 e.Cursor=2;deliver(e,w);assert(w.Cursor()==2&&attempts==1&&warnings==1&&!receiptFailure);
 // A later fall cannot receive the earlier effect.
 e.Cursor=3;offer(3);m_world.life.fall=38;deliver(e,w);
 assert(w.Cursor()==3&&attempts==1&&warnings==2&&!receiptFailure);
 // Native failure is uncertain and must not be retried.
 e.Cursor=4;offer(4);m_world.life.fall=37;nativeOK=false;deliver(e,w);
 assert(w.Cursor()==4&&attempts==2&&warnings==3&&!receiptFailure&&player.recoveryBlocked);
 // Missing local form does not prevent settlement of a confirmed U.
 e.Cursor=5;offer(5);ModManager::Get()->loaded=false;deliver(e,w);
 assert(w.Cursor()==5&&attempts==2&&warnings==4&&!receiptFailure);
 // Genuine failure to write the cursor stays fail-closed. After loading a
 // valid earlier ESS, lost authorization settles without repeating effects.
 e.Cursor=6;offer(6);ModManager::Get()->loaded=true;nativeOK=true;w.writable=false;
 deliver(e,w);assert(receiptFailure&&receiptFailureCampaign&&clears==1&&attempts==3&&w.Cursor()==5);
 deliver(e,w);assert(attempts==3);
 receiptFailure=receiptFailureCampaign=false;w.writable=true;deliver(e,w);
 assert(w.Cursor()==6&&attempts==3&&warnings==5&&!receiptFailure);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/"rescue.cpp";src.write_text(harness)
    exe=Path(tmp)/"rescue"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS confirmed rescue settlement, one-shot effect, stale fall, missing form, native failure and failed checkpoint")

# Execute the actual scratch-inventory reader against the empty states
# produced by a new container and one whose change data has been allocated.
shadow_start=client.index("std::optional<std::map<uint32_t,int>> ShadowCounts(")
shadow_end=client.index("std::optional<LocalStock> ShadowVariants(",shadow_start)
shadow=client[shadow_start:shadow_end]
# Compile the actual pinned upstream GameList implementation, whose empty
# begin() returns a null-valued embedded head (unlike std::vector).
primitives=(root/"Code/client/Games/Primitives.h").read_text()
list_start=primitives.index("struct GameList")
list_start=primitives.rfind("template",0,list_start)
list_end=primitives.index("\n};",list_start)+3
game_list=primitives[list_start:list_end]
with tempfile.TemporaryDirectory() as folder:
    source=Path(folder,"shadow.cpp")
    source.write_text(r'''
#include <map>
#include <optional>
#include <vector>
#include <cstdint>
#include <climits>
#include <cassert>
#include <cstddef>
using std::size_t;
''' + game_list + r'''
struct Base {uint32_t count=0;};
struct Form {uint32_t formID=1;};
struct Entry {Form* form;int count;};
struct Changes {GameList<Entry>* entries=nullptr;};
struct TESObjectREFR {
    Base* base{};Changes* changes{};
    Base* GetContainer(){return base;}
    Changes* GetContainerChanges(){return changes;}
};
'''+shadow+r'''
int main(){
    Base base;Changes changes;TESObjectREFR object{&base,nullptr};
    assert(ShadowCounts(object)&&ShadowCounts(object)->empty());
    object.changes=&changes;
    assert(ShadowCounts(object)&&ShadowCounts(object)->empty());
    GameList<Entry> rows{};changes.entries=&rows;
    assert(ShadowCounts(object)&&ShadowCounts(object)->empty());
    Form form;Entry stack{&form,2};rows.entry.data=&stack;
    assert(ShadowCounts(object)->at(1)==2);
    stack.count=0;assert(ShadowCounts(object)->empty());
    stack.count=-1;assert(!ShadowCounts(object));
    stack.count=INT32_MAX;GameList<Entry>::Entry tail{&stack,nullptr};
    rows.entry.next=&tail;assert(!ShadowCounts(object));
    rows.entry.data=nullptr;assert(!ShadowCounts(object));
    rows.entry.next=nullptr;assert(ShadowCounts(object)->empty());
    base.count=1;changes.entries=nullptr;assert(!ShadowCounts(object));
    object.base=nullptr;assert(!ShadowCounts(object));
}
''')
    exe=Path(folder,"shadow-test")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(source),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert 'if (!sharedTarget.load()&&!ClearShadow())' in client
assert 'nativeDeadline=Clock::now()+5s;\n    open(object,0)' in client
assert 'another native menu remained open until deadline' in client
print("PASS native scratch chest empty state, stock integrity and menu admission diagnostics")

project_stock = client[client.index("bool SetShadow("):client.index("// The scratch copy is not authoritative.")]
with tempfile.TemporaryDirectory() as folder:
    source = Path(folder, "project_stock.cpp")
    source.write_text(r'''
#include <cassert>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
using LocalStock=std::map<std::pair<uint32_t,std::string>,int>;
struct World {};
struct TESBoundObject;
struct TESForm { static TESBoundObject* GetById(uint32_t); };
struct TESBoundObject:TESForm { uint32_t formID; };
TESBoundObject sword{{},1}, potion{{},2};
TESBoundObject* TESForm::GetById(uint32_t id){return id==1?&sword:id==2?&potion:nullptr;}
template<class T> T* Cast(TESBoundObject* p){return p;}
enum class ITEM_REMOVE_REASON { kRemove };
struct TESObjectREFR {
    LocalStock rows;
    std::vector<uint32_t> writes;
    int GetItemCountInInventory(const TESBoundObject* form) {
        int n=0;for(const auto& [key,count]:rows) if(key.first==form->formID)n+=count;return n;
    }
    void AddObjectToContainer(TESBoundObject* form,void*,int delta,void*) {
        writes.push_back(form->formID);
        rows[{form->formID,{}}]+=delta;
    }
    void RemoveItem(TESBoundObject* form,int n,ITEM_REMOVE_REASON,void*,void*) {
        writes.push_back(form->formID);
        if(n==GetItemCountInInventory(form))
            std::erase_if(rows,[&](const auto& row){return row.first.first==form->formID;});
        else rows.at({form->formID,{}})-=n;
    }
};
TESObjectREFR object;
struct {bool load(){return false;}} sharedTarget;
TESObjectREFR* NativeTarget(){return nullptr;}
bool SetOriginalStock(TESObjectREFR&,const LocalStock&){return false;}
TESObjectREFR* Proxy(){return &object;}
bool UnownedProxy(TESObjectREFR&){return true;}
std::optional<LocalStock> ShadowVariants(const TESObjectREFR& ref){return ref.rows;}
std::optional<std::map<uint32_t,int>> ShadowCounts(const TESObjectREFR& ref){
    std::map<uint32_t,int> n;for(const auto& [key,count]:ref.rows)n[key.first]+=count;return n;
}
bool ChangeVariant(TESObjectREFR& ref,const LocalStock::key_type& key,int n){
    ref.writes.push_back(key.first);return ref.rows.emplace(key,n).second;
}
struct ShadowWrite { ~ShadowWrite(){} };
bool menuOpen=true;
bool NativeMenuOpen(){return menuOpen;}
int rebuilt=0;
bool QueueContainerStockRefresh(TESObjectREFR& ref){assert(&ref==&object);++rebuilt;return true;}
void refresh(TESObjectREFR*,const TESBoundObject*){assert(false);}
template<class Fn> Fn* Address(unsigned){return refresh;}
''' + project_stock + r'''
int main(){
    World world;
    const LocalStock::key_type tempered{1,"tempered"}, normal{2,{}}, enchanted{2,"enchanted"};
    object.rows={{tempered,1},{normal,2}};
    auto desired=object.rows;desired[normal]=3;
    bool requested=false;
    assert(SetShadow(world,desired,&requested) && requested);
    assert(object.rows==desired && object.writes==std::vector<uint32_t>{2} && rebuilt==1);
    requested=false;object.writes.clear();
    assert(SetShadow(world,desired,&requested) && !requested && object.writes.empty() && rebuilt==1);
    desired[enchanted]=1;
    assert(SetShadow(world,desired,&requested) && requested && object.rows==desired);
    assert((object.writes==std::vector<uint32_t>{2,2,2}) && rebuilt==2);
    requested=false;menuOpen=false;desired.erase(normal);desired.erase(enchanted);
    assert(SetShadow(world,desired,&requested) && !requested && object.rows==desired && rebuilt==2);
}
''')
    exe = Path(folder, "project_stock")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS native trade projection preserves unaffected rows and rebuilds the open list once per change")

# Automatic campaign receipts use durable server confirmation while the
# local replica catches up. The old explicit/nonautomatic path stays strict.
# The executable ledger tests in check_state3 exercise matching/conflicts.
journal=(root/"Code/client/Services/Generic/QuestJournal.cpp").read_text()
confirm=journal[journal.index("bool CampaignAccess::ConfirmReceipt("):journal.index("std::optional<CampaignAccess::Identity> CampaignAccess::LocalIdentity(")]
assert confirm.index("view.MatchesReceipt(")<confirm.index("if (replicated) return true;")<confirm.index("nextPull={};")<confirm.index("return Automatic()&&view.AcceptServerReceipt(")
assert "if (!identity || stream!=identity->Save.Campaign) return false;" in confirm
# A confirmed deposit must be relayed on the very ACK that exposes it.
poll=server[server.index("        if (e.Op==TradeOp::Poll)"):server.index("        if (e.Op==TradeOp::Return)")]
assert poll.index("const auto priorConfirmed=ledger.ConfirmedCursor(user)")<poll.index("if (!ledger.Ack(user,e.Cursor)) return;")<poll.index("if(e.Cursor>priorConfirmed")
assert "row.count<0" in poll and "ShowStock(ledger,*other,p,token,id,e.Cursor)" in poll
assert "ShowStock(ledger,p,*other,token,id,e.Cursor)" in poll
assert "reset.BeforePlusOne=depositor" in server and "reset.Cursor=receipt" in server
assert "StockReceipt{e.BeforePlusOne,e.Cursor}" in client
assert 'const bool acknowledged=Send({TradeOp::Poll,peer,session,w.Cursor(),0,w.Stream()});' in client
assert 'if (e.Op==TradeOp::Accept || e.Op==TradeOp::Take)' in server
assert poll.count("ShowStock(")==2
assert "for (const auto id:changed)" in client and "const int delta=rebuild?-before:desiredPlain-before" in client
assert "OfferRescueStock(ledger,*other,active,token,uuid,ledger.ConfirmedCursor(active.accountB))" in poll
assert "OfferRescueStock(ledger,p,s,token,uuid,e.Cursor)" in poll

assert "nextPull=now+std::chrono::milliseconds(500);" in journal
assert "if (now<nextPull || (pending.Nonce && now<pendingDeadline)) return;" in journal
# Quest permits now use the immediate action path rather than waking the history poll.
assert "SendLiveQuestClaim(world,deferredQuestPickup->Claim.Encode()" in journal
assert "request.PickupClaim" not in journal[journal.index("void QuestService::PollCampaign("):journal.index("void QuestService::OnCampaignRecord(")]
assert "const auto retry=Clock::now()+250ms;" in client
assert "if (pollAt>retry) pollAt=retry;" in client
assert "pollAt=now+(!walletReady?250ms:" in client
assert "(session||m_world.ctx().at<PlayerService>().LocalFallenToken())?1s:5s);" in client
assert "CampaignAccess::ConfirmReceipt(m_world,e.Stream,w.Stream(),w.Cursor(),e.Cursor," in client
print("PASS bounded receipt retry/replication wakeup wiring (not measured in Skyrim)")
