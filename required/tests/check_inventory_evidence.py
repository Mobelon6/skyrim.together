"""Exercise real evidence reducer and corrected base-container count, without Skyrim."""
from pathlib import Path
import subprocess
import tempfile
import sys

root=Path(sys.argv[1])/"Code"
base=(root/"client/Games/Skyrim/Components/TESContainer.cpp").read_text()
start=base.index("int64_t TESContainer::GetItemCount(")
body=base[start:]
service=(root/"client/Services/Generic/InventoryService.cpp").read_text()
assert "containerChangedEvent.RegisterSink(this)" in service
assert "m_world.GetRunner().Queue([this,copy]" in service
assert "m_evidenceBaseline.reset()" in service
assert "STM_INVENTORY_EVIDENCE" in service
assert "CampaignJournal::" not in service
assert "m_evidenceEndpoints.clear()" in service
assert "object->parentCell!=player.parentCell" in service
assert "world.view<FormIdComponent,ObjectComponent>()" in service
code=r'''
#include "InventoryEvidence.h"
#include <cassert>
#include <cstdint>
struct TESForm{};
struct TESContainer {
    struct Entry { uint32_t count; TESForm* form; };
    Entry** entries; uint32_t count;
    int64_t GetItemCount(TESForm*) const noexcept;
};
'''+body+r'''
int main(){
    using namespace InventoryEvidence;
    TESForm a,b;
    TESContainer::Entry x{2,&a},y{3,&a},z{99,&b};
    TESContainer::Entry* entries[]={&x,nullptr,&y,&z};
    TESContainer container{entries,4};
    assert(container.GetItemCount(&a)==5 && container.GetItemCount(&b)==99);
    assert(container.GetItemCount(nullptr)==0);
    Counts before{{101,5},{102,2}},after{{101,4},{102,2},{103,1}};
    std::vector<Transfer> transfers{{Player,200,101,3},{200,Player,101,2}};
    auto result=Compare(before,after,transfers);
    assert(result.Valid && result.Rows.size()==2);
    assert(result.Rows[0].Item==101 && result.Rows[0].Expected==-1 && result.Rows[0].State==Status::MatchedNet);
    assert(result.Rows[1].Item==103 && result.Rows[1].State==Status::Unexplained);
    transfers.push_back({0,Player,103,2});
    result=Compare(before,after,transfers);
    assert(result.Rows[1].State==Status::Mismatch);
    result=Compare({{101,5}},{{101,5}},{{Player,200,101,1},{200,Player,101,1}});
    assert(result.Valid && result.Rows.size()==1 && result.Rows[0].State==Status::MatchedNet);
    result=Compare(before,after,{{Player,200,101,-1}});
    assert(!result.Valid && result.Rows[0].State==Status::Invalid);
    result=Compare(before,after,{{0,0,101,1}});
    assert(!result.Valid);
    result=Compare({{101,-1}},after,{});
    assert(!result.Valid);
    // Standard and ESL slot remaps, case normalization and ambiguous mappings.
    auto k=Resolve(0x04001234,{{4,false,"Patch.ESP"},{9,true,"Light.esl"}});
    assert(k && k->Plugin=="patch.esp" && k->Local==0x1234);
    auto remap=Resolve(0x08001234,{{8,false,"patch.esp"}});
    assert(remap && remap->Plugin==k->Plugin && remap->Local==k->Local);
    k=Resolve(0xFE009ABC,{{9,true,"Light.esl"}});
    assert(k && k->Plugin=="light.esl" && k->Local==0xABC);
    assert(!Resolve(0xFF000001,{{255,false,"Dynamic.esp"}}));
    assert(!Resolve(0x04001234,{{4,false,"A.esp"},{4,false,"B.esp"}}));
    assert(!Resolve(0x04001234,{{4,false,"A.esp"},{5,false,"a.ESP"}}));
    assert(!Resolve(0x04001234,{{4,true,"A.esl"}}));
    // The counterpart must have snapshots on both sides of the interval.
    transfers={{Player,200,101,3},{200,Player,101,2}};
    result=Compare(before,after,transfers);
    Endpoints start{{200,{9,12,{{101,7}}}}},end{{200,{9,12,{{101,8}}}}};
    auto paired=CompareEndpoints(start,end,transfers,result);
    assert(paired.size()==1 && paired[0].PlayerNet==-1 && paired[0].OtherNet==1 &&
        paired[0].State==PairStatus::MatchedBothNets);
    assert(CompareEndpoints({},end,transfers,result)[0].State==PairStatus::MissingSnapshot);
    end[200].Entity=13;
    assert(CompareEndpoints(start,end,transfers,result)[0].State==PairStatus::ChangedEndpoint);
    end[200].Entity=12;end[200].Items[101]=9;
    assert(CompareEndpoints(start,end,transfers,result)[0].State==PairStatus::OtherMismatch);
    auto wrong=Compare(before,before,transfers);
    assert(CompareEndpoints(start,end,transfers,wrong)[0].State==PairStatus::PlayerMismatch);
    // Distinct counterparties must not be treated as one transaction.
    transfers={{Player,200,101,2},{300,Player,101,1}};
    paired=CompareEndpoints(start,end,transfers,Compare(before,after,transfers));
    assert(paired.size()==2 && paired[1].State==PairStatus::MissingSnapshot);
    Counts n{{101,INT64_MAX}};
    assert(!Accumulate(n,101,1) && !Accumulate(n,0,1));
}
'''
with tempfile.TemporaryDirectory() as work:
    p=Path(work)
    (p/"test.cpp").write_text(code)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I",str(root/"common"),str(p/"test.cpp"),"-o",str(p/"test")],check=True)
    subprocess.run([str(p/"test")],check=True)
print("PASS inventory evidence net reconciliation and actual base-container count")


# QA-01 F: execute the actual native read admission and shared stock
# predicate. Native inventory construction and reference readiness are modeled.
object_source=(root/"client/Services/Generic/ObjectService.cpp").read_text()
stock_header=(root/"common/SharedContainerDelta.h").read_text()
server_object=(root/"server/Services/ObjectService.cpp").read_text()
read_stock=object_source[object_source.index("bool ReadContainerInventory("):object_source.index("// Unknown extra data")]
stock_predicate=stock_header[stock_header.index("inline bool ComparableSharedItem("):stock_header.index("// Only the shared remainder")]
stock_test=r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
struct GameId{uint32_t ModId{},BaseId{};explicit operator bool()const{return BaseId!=0;}};
struct Inventory{
 struct Entry{
  GameId BaseId{},ExtraPoisonId{},ExtraEnchantId{};int Count{},ExtraSoulLevel{};
  float ExtraCharge{},ExtraHealth{};bool IsQuestItem{},worn{},nameKnown=true,effectsKnown{};
  bool IsWorn()const{return worn;}bool HasUsableNameData()const{return nameKnown;}
  bool HasResolvedEnchantEffects()const{return effectsKnown;}
 };
 std::vector<Entry> Entries;
};
struct Changes{void* entries{};};
struct TESObjectREFR{
 Changes changes;bool ready=true,hasChanges=true;Inventory value;
 Changes* GetContainerChanges(){return hasChanges?&changes:nullptr;}
 Inventory GetInventory(){return value;}
};
bool IsReadyContainer(TESObjectREFR* r,bool){return r&&r->ready;}
"""+stock_predicate+read_stock+r"""
int main(){
 TESObjectREFR ref;Inventory result;
 Inventory::Entry row;row.BaseId={1,123};row.Count=3;
 result.Entries={row};
 assert(!ReadContainerInventory(&ref,result)&&result.Entries.size()==1);
 ref.changes.entries=&ref;
 assert(ReadContainerInventory(&ref,result)&&result.Entries.empty());
 assert(KnownCorpseStock(result)&&!KnownCorpseStock(result,false));
 auto worn=row;worn.worn=true;result.Entries={worn};
 assert(KnownCorpseStock(result)&&!KnownSharedStock(result)&&result.Entries[0].worn);
 result.Entries[0].nameKnown=false;assert(!KnownCorpseStock(result));
 ref.value.Entries={row};assert(ReadContainerInventory(&ref,result)&&result.Entries[0].Count==3);
 ref.value.Entries[0].BaseId={};
 assert(!ReadContainerInventory(&ref,result)&&result.Entries[0].BaseId.BaseId==123);
 ref.value.Entries[0]=row;ref.value.Entries[0].Count=-2;
 assert(!ReadContainerInventory(&ref,result)&&result.Entries[0].Count==3);
 ref.value.Entries[0]=row;ref.value.Entries[0].nameKnown=false;
 assert(!ReadContainerInventory(&ref,result));
 ref.value.Entries.clear();assert(ReadContainerInventory(&ref,result)&&result.Entries.empty());
}
"""
assert server_object.index("if (!KnownSharedStock(object.CurrentInventory))")<server_object.index("current.InventoryGeneration=1;")
assert "if (unresolvedSaved)" in server_object and "result.HasInventory=false;" in server_object
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"stock_admission.cpp";cpp.write_text(stock_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS shared stock admission: unknown native data stays unknown; known empty remains valid")



# QA-01 F: execute the real identity mapping and native metadata reader
# against stubbed native objects (no live engine or ABI assertion).
native_ref=(root/"client/Games/Skyrim/TESObjectREFR.cpp").read_text()
map_fn=native_ref[native_ref.index("bool MapNativeInventoryForm("):native_ref.index("void QueueReferenceInventoryChange(")]
meta_start=native_ref.index("void TESObjectREFR::GetItemFromExtraData(")
meta_reader=native_ref[meta_start:native_ref.index("\nnamespace\n{",meta_start)]
native_meta_test=r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <map>
struct GameId {
 uint32_t ModId{},BaseId{};
 explicit operator bool() const {return ModId||BaseId;}
};
struct ModSystem {
 bool GetServerModId(uint32_t form,GameId& id) {
  if((form>>24)==0xfe)return false;
  id={form>>24==0xff?0xffffffffu:0u,form&0xffffffu};
  return true; // also models unregistered standard plugin -> zero slot
 }
 uint32_t GetGameId(const GameId& id) {return id.ModId==0?id.BaseId:0;}
};
struct World {ModSystem mods;static World& Get(){static World w;return w;}ModSystem& GetModSystem(){return mods;}};
enum class FormType{Weapon,Other};
struct TESForm{uint32_t formID{};FormType formType{};static TESForm* GetById(uint32_t id){static TESForm form{123,FormType::Weapon};return id==123?&form:nullptr;}};
enum class ExtraDataType {Count,Charge,Enchantment,Health,Poison,Soul,TextDisplayData,Worn,WornLeft};
struct ExtraCount{int count{};};
struct ExtraCharge{float fCharge{};};
struct EffectItem{TESForm* pEffectSetting{};struct{float fMagnitude{};int iArea{},iDuration{};}data;float fRawCost{};};
struct Enchantment:TESForm{std::vector<EffectItem*> listOfEffects;};
struct ExtraEnchantment{Enchantment* pEnchantment{};uint16_t usCharge{};bool bRemoveOnUnequip{};};
struct ExtraHealth{float fHealth{};};
struct ExtraPoison{TESForm* pPoison{};uint32_t uiCount{};};
struct ExtraSoul{uint8_t cSoul{};};
struct ExtraTextDisplayData{struct{const char* AsAscii(){return "";}}DisplayName;uint16_t usCustomNameLength{};void* pDisplayNameText{};void* pOwnerQuest{};int iOwnerInstance{-1};};
struct ExtraDataList{
 std::map<ExtraDataType,void*> extras;bool quest{};
 void* GetByType(ExtraDataType type){auto i=extras.find(type);return i==extras.end()?nullptr:i->second;}
 bool Contains(ExtraDataType type){return GetByType(type)!=nullptr;}
 bool HasQuestObjectAlias(){return quest;}
};
template<class T>T* Cast(void* p){return static_cast<T*>(p);}
struct Inventory{
 struct EffectItem{float Magnitude{},RawCost{};int Area{},Duration{};GameId EffectId{};};
 struct Entry{
  GameId BaseId{},ExtraEnchantId{},ExtraPoisonId{};int Count{1},ExtraSoulLevel{};
  float ExtraCharge{},ExtraHealth{};uint16_t ExtraEnchantCharge{};uint32_t ExtraPoisonCount{};
  bool ExtraChargePresent{},ExtraEnchantRemoveUnequip{},ExtraNameUnresolved{},ExtraWorn{},ExtraWornLeft{},IsQuestItem{};
  struct{std::vector<EffectItem> Effects;bool IsWeapon{};}EnchantData;
  std::string ExtraName;static constexpr size_t MaxNameBytes=1024;
  bool HasResolvedEnchantEffects()const{return !EnchantData.Effects.empty();}
 };
};
struct TESObjectREFR{static void GetItemFromExtraData(Inventory::Entry&,ExtraDataList*)noexcept;};
"""+map_fn+meta_reader+r"""
int main(){
 auto& mods=World::Get().GetModSystem();GameId id{8,8};
 assert(MapNativeInventoryForm(mods,123,id)&&id.BaseId==123);
 assert(!MapNativeInventoryForm(mods,0x0200007b,id)&&!id);
 assert(!MapNativeInventoryForm(mods,0xfe00007b,id)&&!id);
 assert(MapNativeInventoryForm(mods,0xff00007b,id)&&id.ModId==0xffffffffu);
 auto read=[](ExtraDataList& list){Inventory::Entry e;e.BaseId={0,123};TESObjectREFR::GetItemFromExtraData(e,&list);return e;};
 ExtraDataList list;assert(read(list).BaseId);
 ExtraCount count{4};list.extras[ExtraDataType::Count]=&count;
 ExtraPoison poison{};list.extras[ExtraDataType::Poison]=&poison;
 auto invalid=read(list);assert(!invalid.BaseId&&invalid.Count==4);
 TESForm unregistered{0x0200007b};poison.pPoison=&unregistered;assert(!read(list).BaseId);
 TESForm registered{123};poison.pPoison=&registered;assert(read(list).ExtraPoisonId.BaseId==123&&read(list).BaseId);
 list.extras.erase(ExtraDataType::Poison);
 ExtraEnchantment extra{};list.extras[ExtraDataType::Enchantment]=&extra;
 assert(!read(list).BaseId);
 Enchantment enchant{};enchant.formID=0x0200007b;extra.pEnchantment=&enchant;assert(!read(list).BaseId);
 enchant.formID=123;assert(read(list).BaseId&&read(list).ExtraEnchantId.BaseId==123);
 enchant.formID=0xff000001;assert(!read(list).BaseId); // missing dynamic effect
 EffectItem effect{};enchant.listOfEffects={&effect};assert(!read(list).BaseId);
 effect.pEffectSetting=&unregistered;assert(!read(list).BaseId);
 effect.pEffectSetting=&registered;auto good=read(list);assert(good.BaseId&&good.EnchantData.IsWeapon&&good.EnchantData.Effects.size()==1);
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"native_metadata.cpp";cpp.write_text(native_meta_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native item metadata: exact mapped identity; unresolved enchantment/poison remains unknown")


# QA-01 F: production removal selection and complete debit preflight.
# Native inventory lists and read locks are modeled; actual ABI is not tested.
removal_start=object_source.index("struct NativeRemoval")
removal_code=object_source[removal_start:object_source.index("int64_t MatchingCount(",removal_start)]
removal_test=r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>
enum class ExtraDataType{Count,Health,Charge,Enchantment,Poison,Soul,TextDisplayData,Worn,WornLeft,Unknown};
struct Extra{ExtraDataType type;Extra* next{};ExtraDataType GetType(){return type;}};
struct Lock{void LockForRead(){}void UnlockRead(){}};
struct ExtraDataList{Lock lock;Extra* data{};int count{1};int variant{};bool quest{};};
struct TESForm{uint32_t formID{};static TESForm* GetById(uint32_t);};
struct TESBoundObject:TESForm{};
TESBoundObject base{{123}};
TESForm* TESForm::GetById(uint32_t id){return id==123?&base:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Inventory{
 struct Entry{
  uint32_t BaseId{};int Count{},variant{};bool IsQuestItem{},ExtraWorn{},ExtraWornLeft{};
  bool CanBeMerged(const Entry& e)const{return BaseId==e.BaseId&&variant==e.variant&&IsQuestItem==e.IsQuestItem&&ExtraWorn==e.ExtraWorn&&ExtraWornLeft==e.ExtraWornLeft;}
  bool ContainsExtraData()const{return variant||IsQuestItem||ExtraWorn||ExtraWornLeft;}
 };
 std::vector<Entry> Entries;
};
struct Change{TESBoundObject* form{};std::vector<ExtraDataList*>* dataList{};};
struct Changes{std::vector<Change*>* entries{};};
struct TESObjectREFR{
 Changes changes;
 Changes* GetContainerChanges(){return &changes;}
 static void GetItemFromExtraData(Inventory::Entry& e,ExtraDataList* extra){e.Count=extra->count;e.variant=extra->variant;e.IsQuestItem=extra->quest;}
};
struct ModSystem{uint32_t GetGameId(uint32_t id){return id;}};
struct World{ModSystem mods;ModSystem& GetModSystem(){return mods;}};
"""+removal_code+r"""
int main(){
 World world;TESObjectREFR ref;
 Extra count{ExtraDataType::Count},unknown{ExtraDataType::Unknown};
 ExtraDataList safe{},unsafe{},other{};
 safe.data=&count;safe.count=2;safe.variant=1;
 unsafe.data=&unknown;unsafe.count=4;unsafe.variant=1;
 other.data=&count;other.count=4;other.variant=2;
 std::vector<ExtraDataList*> lists{&safe,&unsafe,&other};
 Change change{&base,&lists};std::vector<Change*> changes{&change};ref.changes.entries=&changes;
 Inventory debit;Inventory::Entry row{};row.BaseId=123;row.Count=3;row.variant=1;debit.Entries={row};
 auto first=FindNativeRemoval(&ref,&base,row);assert(first&&first->Count==2);
 assert(!CanRemoveSharedStacks(world,&ref,debit,false)); // cannot remove only the safe part
 row.Count=2;debit.Entries={row};assert(CanRemoveSharedStacks(world,&ref,debit,false));
 debit.Entries.push_back(row);assert(!CanRemoveSharedStacks(world,&ref,debit,false)); // same list cannot cover both rows
 ExtraDataList second{};second.data=&count;second.count=2;second.variant=1;lists.push_back(&second);
 assert(CanRemoveSharedStacks(world,&ref,debit,false));
 second.quest=true;assert(!CanRemoveSharedStacks(world,&ref,debit,false));
 second.quest=false;second.count=1;assert(!CanRemoveSharedStacks(world,&ref,debit,false));
 lists.clear();row.variant=0;debit.Entries={row,row};assert(CanRemoveSharedStacks(world,&ref,debit,false)); // plain base; current count established by caller
 row.BaseId=999;debit.Entries={row};assert(!CanRemoveSharedStacks(world,&ref,debit,false));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"native_removal.cpp";cpp.write_text(removal_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
apply_start=object_source.index("bool ApplyNativeSharedInventory(")
apply_code=object_source[apply_start:object_source.index("bool CorpseIdentity(",apply_start)]
assert apply_code.count("if(!CanRemoveSharedStacks(world,ref,before,corpse))return false;")==2
assert apply_code.index("CanRemoveSharedStacks(")<apply_code.index("ref->AddOrRemoveItem(entry);")
assert apply_code.rindex("CanRemoveSharedStacks(")<apply_code.index("ref->RemoveItem(")
delta_start=object_source.index("void ObjectService::OnSharedInventoryDelta(")
delta_code=object_source[delta_start:object_source.index("void ObjectService::OnAssignObjectsResponse(",delta_start)]
assert delta_code.index("if(delta==message.Item.Count&&delta)")<delta_code.index("KeepPendingInventory(form,pending);")
assert delta_code.index("KeepPendingInventory(form,pending);")<delta_code.rindex("RequestSharedSnapshot(id);")
print("PASS native debit capacity: split lists, unsupported extras, protected rows and pending delta routing")


# QA-01 F: admission shared with actual native read fixture above;
# check that owner/assignment/publish and client pending paths use it.
corpse_server=(root/"server/Services/CharacterService.cpp").read_text()
inventory_server=(root/"server/Services/InventoryService.cpp").read_text()
snapshot=inventory_server[inventory_server.index("void InventoryService::OnInventorySnapshot("):inventory_server.index("void InventoryService::OnEquipmentChanges(")]
assert snapshot.index("if(placedCorpse&&!KnownCorpseStock(")<snapshot.index("inventory.Content = message.CurrentInventory;")
assert "bool unresolved=savedCandidate&&!KnownCorpseStock(" in corpse_server
assert "prior.Cell==message.CellId" in corpse_server
assert "KnownCorpseStock(*prior.CorpseInventory)" in corpse_server
assert "(placedCorpse?knownCorpse:message.HasNativeInventory)" in corpse_server
publish=corpse_server[corpse_server.index("bool CharacterService::PublishCorpseInventory("):corpse_server.index("void CharacterService::RefreshCorpseInventories(")]
assert publish.index("!KnownCorpseStock(")<publish.index("snapshot.CurrentInventory=inventory->Content;")
receive=object_source[object_source.index("void ObjectService::OnSharedCorpseSnapshot("):object_source.index("bool ObjectService::ApplySharedCorpseInventory(")]
assert receive.index("!KnownCorpseStock(message.CurrentInventory)")<receive.index("PendingInventorySave::Store(")
print("PASS placed corpse known-stock admission and same-cell retained recovery routing")


# QA-01 F: execute actual reset reply classification and acceptance.
# No engine/transport timing assumed; the direct reply is distinct from
# ordinary assignments and catch-up, including a rejected reset.
reset_start=stock_header.index("inline constexpr bool IsNativeResetReply(")
reset_code=stock_header[reset_start:stock_header.index("// Identical representation rules",reset_start)]
reset_test=r"""
#include <cassert>
#include <cstdint>
#include <limits>
"""+reset_code+r"""
int main(){
 assert(!IsNativeResetReply(false,false,false));
 assert(!IsNativeResetReply(false,true,false));
 assert(!IsNativeResetReply(true,false,false));
 assert(!IsNativeResetReply(true,false,true));
 assert(!IsNativeResetReply(true,true,true));
 assert(IsNativeResetReply(true,true,false));
 assert(NativeResetAccepted(2,3,true,true));
 assert(!NativeResetAccepted(2,1,false,true));
 assert(!NativeResetAccepted(2,3,false,true));
 assert(!NativeResetAccepted(2,3,true,false));
 assert(!NativeResetAccepted(2,4,true,true));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"reset_reply.cpp";cpp.write_text(reset_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assign_start=object_source.index("void ObjectService::OnAssignObjectsResponse(")
assign=object_source[assign_start:object_source.index("entt::entity ObjectService::CreateObjectEntity(",assign_start)]
assert assign.index("!IsNativeResetReply(")<assign.index("data.InventoryGeneration<seen->second")
assert assign.index("!IsNativeResetReply(")<assign.index("if (data.InventoryOnly)")
assert assign.index("!IsNativeResetReply(")<assign.index("KeepPendingInventory(form,data);")
assert "else if(data.NativeReset)continue;" in assign
assert "result.NativeReset=object.NativeReset;" in server_object
assert "result.NativeReset=false;" in server_object
restore=object_source[object_source.index("bool ObjectService::RestorePendingInventory("):object_source.index("void ObjectService::KeepPendingInventory(")]
assert restore.index("m_nativeResets.contains(ref->formID)")<restore.index("PendingInventorySave::Read(")
print("PASS native reset reply admission: unrelated replies cannot mutate or acknowledge a new native cycle")
