"""QA-01/F production shared inventory helpers and admission routes, with modeled native APIs."""
from pathlib import Path
import subprocess
import tempfile
import sys

root=Path(sys.argv[1])/"Code"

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
  struct Effect{GameId EffectId{};float Magnitude{},RawCost{};};
  struct{std::vector<Effect> Effects;} EnchantData;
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
 auto enchanted=row;enchanted.ExtraEnchantId={0xffffffffu,1};enchanted.effectsKnown=true;
 enchanted.EnchantData.Effects.push_back({{1,123},1.f,2.f});
 ref.value.Entries={enchanted};assert(ReadContainerInventory(&ref,result));
 ref.value.Entries[0].EnchantData.Effects[0].Magnitude=NAN;
 assert(!ReadContainerInventory(&ref,result));
 ref.value.Entries[0]=enchanted;ref.value.Entries[0].EnchantData.Effects[0].RawCost=INFINITY;
 assert(!ReadContainerInventory(&ref,result));
 ref.value.Entries[0]=enchanted;ref.value.Entries[0].EnchantData.Effects[0].EffectId.ModId=0xffffffffu;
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


# QA-01 F: actual placed-object and trade form mapping, including the
# standard-plugin zero-slot alias and masked network base IDs.
trade_source=(root/"client/Services/Generic/NativeTrade.cpp").read_text()
placed=object_source[object_source.index("bool MapPlacedObjectId("):object_source.index("\n}\nGameId ObjectService::SharedContainerId(")]
resolve=trade_source[trade_source.index("TESForm* ResolveTradeForm("):trade_source.index("bool ReadExtra(")]
capture=trade_source[trade_source.index("bool Capture("):trade_source.index("std::optional<int64_t> KnownTradeCount(")]
quest_source=(root/"client/Services/Generic/QuestService.cpp").read_text()
personal_id=trade_source[trade_source.index("GameId PointId("):trade_source.index("uint32_t Owner(")]
lumber_id=quest_source[quest_source.index("bool MapHomeId("):quest_source.index("// Observe one native item")]
identity_test=r"""
#include <cassert>
#include <cstdint>
#include <vector>
struct GameId{
 uint32_t ModId{},BaseId{};
 explicit operator bool()const{return ModId||BaseId;}
 bool operator==(const GameId&)const=default;
};
struct ModSystem{
 bool GetServerModId(uint32_t form,GameId& id){
  if((form>>24)==0xfe)return false;
  id={form>>24==0xff?0xffffffffu:0u,form&0xffffffu};
  return true;
 }
 uint32_t GetGameId(const GameId& id){return id.ModId==0?id.BaseId&0xffffffu:0;}
};
struct World{ModSystem mods;static bool Exists(){return true;}static World& Get(){static World w;return w;}ModSystem& GetModSystem(){return mods;}};
namespace NativeHomePurchase {uint32_t lumberForm=0x300e;uint32_t LumberForm(){return lumberForm;}}
struct TESForm{uint32_t formID{};static TESForm* GetById(uint32_t);};
struct TESBoundObject:TESForm{};
TESBoundObject known{{123}},unmapped{{0x0200007b}};
TESForm* TESForm::GetById(uint32_t id){return id==123?&known:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Inventory{
 struct Entry{
  GameId BaseId{},ExtraEnchantId{},ExtraPoisonId{};int Count{};
  struct Effect{GameId EffectId{};};
  struct{std::vector<Effect> Effects;} EnchantData;
  bool ContainsExtraData()const{return false;}
 };
};
bool Supported(const Inventory::Entry& e){return e.BaseId&&e.Count>0&&e.BaseId.ModId!=0xffffffffu;}
struct ExtraDataList{};
struct Row{TESBoundObject* form{};std::vector<ExtraDataList*>* dataList{};bool IsQuestObject(){return false;}};
struct Changes{std::vector<Row*>* entries{};};
struct TESObjectREFR{Changes* GetContainerChanges(){return nullptr;}};
bool ReadExtra(ExtraDataList*,Inventory::Entry&,bool=false){return true;}
"""+placed+resolve+capture+personal_id+lumber_id+r"""
int main(){
 auto& mods=World::Get().GetModSystem();GameId id{9,9};
 assert(MapPlacedObjectId(mods,123,id)&&id.BaseId==123);
 assert(PointId(123)==id);
 assert(MapHomeId(mods,123,id)&&id==PointId(123));
 assert(ResolveHomeId(mods,id)==123);
 for(auto form:{0u,0x0200007bu,0xfe00007bu,0xff00007bu}){
  id={9,9};assert(!MapHomeId(mods,form,id)&&!id);
 }
 assert(!ResolveHomeId(mods,{0,0x0100007b}));
 assert(!ResolveHomeId(mods,{99,123}));
 assert(!ResolveHomeId(mods,{0xffffffffu,123}));
 assert(!ResolveHomeId(mods,{}));
 assert(!PointId(0));assert(!PointId(0x0200007b));assert(!PointId(0xfe00007b));assert(!PointId(0xff00007b));
 const GameId lumber{0,0x300e}, maskedLumber{0,0x0100300e};
 assert(LumberId(World::Get())==lumber);
 assert(mods.GetGameId(maskedLumber)==NativeHomePurchase::LumberForm());
 assert(maskedLumber!=LumberId(World::Get()));
 for(auto form:{0u,0x0200300eu,0xfe00300eu,0xff00300eu}){
  NativeHomePurchase::lumberForm=form;assert(!LumberId(World::Get()));
 }
 assert(!MapPlacedObjectId(mods,0x0200007b,id)&&!id);
 assert(!MapPlacedObjectId(mods,0xfe00007b,id)&&!id);
 assert(!MapPlacedObjectId(mods,0xff00007b,id)&&!id);
 assert(ResolveTradeForm(mods,{0,123})==&known);
 assert(!ResolveTradeForm(mods,{0,0x0100007b})); // masked alias
 assert(!ResolveTradeForm(mods,{99,123}));
 assert(!ResolveTradeForm(mods,{0xffffffffu,123}));
 TESObjectREFR from;Inventory::Entry item{};
 assert(Capture(from,&known,nullptr,2,item)&&item.Count==2);
 assert(!Capture(from,&unmapped,nullptr,2,item));
 assert(!Capture(from,&known,nullptr,0,item));
 item={};item.BaseId={0,123};item.Count=1;
 assert(ResolveItem(item));
 item.ExtraPoisonId={0,0x0100007b};assert(!ResolveItem(item));
 item.ExtraPoisonId={};item.ExtraEnchantId={0,0x0100007b};assert(!ResolveItem(item));
 item.ExtraEnchantId={0xffffffffu,1};item.EnchantData.Effects={{{0,123}}};
 assert(ResolveItem(item));
 item.EnchantData.Effects[0].EffectId={0,0x0100007b};assert(!ResolveItem(item));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"stock_trade_identity.cpp";cpp.write_text(identity_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert "MapPlacedObjectId(m_world.GetModSystem(),vendorForm,view)" in object_source
assert "MapPlacedObjectId(mods,ref->formID,data.Id)" in object_source
assert "MapPlacedObjectId(mods,cell->formID,data.CellId)" in object_source
assert "MapPlacedObjectId(mods,space->formID,data.WorldSpaceId)" in object_source
assert "request.Id=PointId(form)" in trade_source
assert "const auto id=LumberId(world);" in quest_source
assert "aUpdate.Id&&aUpdate.Id==LumberId(m_world)" in quest_source
home_send=quest_source[quest_source.index("void PumpHomeState("):quest_source.index("void NativeHomePurchase::ObservedRoom(")]
home_receive=quest_source[quest_source.index("void QuestService::OnQuestUpdate("):quest_source.index("// Recovery reports have their own guarded path")]
assert home_send.count("MapHomeId(world.GetModSystem(),")==19 and "GetServerModId(" not in home_send
assert home_receive.count("ResolveHomeId(")==14 and ".GetGameId(" not in home_receive
print("PASS placed stock, trade, personal point, lumber and estate identities: exact round-trip before native action")


# QA-01 F: execute the actual native signed-count reducer used by common
# snapshots and exact trade/escrow readback; no engine calls in the fixture.
native_reducer=native_ref[native_ref.index("void AppendNativeInventoryCount("):native_ref.index("\n}\n\nInventory TESObjectREFR::GetInventory()",native_ref.index("void AppendNativeInventoryCount("))]
reducer_test=r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>
struct Inventory {
 struct Entry{
  uint32_t BaseId{};int32_t Count{};unsigned variant{};bool quest{},known=true;
  bool ContainsExtraData()const{return variant||quest||!known;}
  bool CanBeMerged(const Entry& rhs)const{return known&&rhs.known&&BaseId==rhs.BaseId&&variant==rhs.variant&&quest==rhs.quest;}
 };
 std::vector<Entry> Entries;
 template<class F> void RemoveByFilter(F f){std::erase_if(Entries,f);}
};
"""+native_reducer+r"""
int main(){
 Inventory stock,changes;
 Inventory::Entry plain{123,2},second{123,3},other{7,9},delta{123,-4};
 stock.Entries={plain,second,other};changes.Entries={delta};
 MergeNativeInventoryChanges(stock,changes);
 assert(stock.Entries.size()==2&&stock.Entries[0].BaseId==7&&stock.Entries[1].Count==1);
 stock.Entries={plain,second};changes.Entries={{123,-5}};
 MergeNativeInventoryChanges(stock,changes);assert(stock.Entries.empty());
 // A native modified stack consumes the plain base portion, not the
 // same number again from the modified instance.
 stock.Entries={plain,second};changes.Entries={{123,3,1},{123,-4}};
 MergeNativeInventoryChanges(stock,changes);
 assert(stock.Entries.size()==2&&stock.Entries[0].variant==1&&stock.Entries[0].Count==3&&stock.Entries[1].Count==1);
 stock.Entries={plain,second};changes.Entries={{123,-6}};
 MergeNativeInventoryChanges(stock,changes);assert(stock.Entries.size()==1&&stock.Entries[0].Count==-1);
 stock={};changes={};
 const auto big=std::numeric_limits<int32_t>::max();
 AppendNativeInventoryCount(stock,plain,int64_t(big)+3);
 assert(stock.Entries.size()==2&&stock.Entries[0].Count==big&&stock.Entries[1].Count==3);
 changes.Entries={{123,-big},{123,-2}};
 MergeNativeInventoryChanges(stock,changes);assert(stock.Entries.size()==1&&stock.Entries[0].Count==1);
 stock={};changes.Entries={{123,big,1},{123,10,1}};
 MergeNativeInventoryChanges(stock,changes);
 assert(stock.Entries.size()==2&&stock.Entries[0].Count==big&&stock.Entries[1].Count==10);
 stock={};changes.Entries={{123,-big},{123,-big}};
 MergeNativeInventoryChanges(stock,changes);
 assert(stock.Entries.size()==2&&int64_t(stock.Entries[0].Count)+stock.Entries[1].Count==-2LL*big);
 stock.Entries={{123,4}};changes.Entries={{0,2},{0,3},{123,1,1,true}};
 MergeNativeInventoryChanges(stock,changes);assert(stock.Entries.size()==4); // unknown and quest remain distinct
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"native_inventory_reducer.cpp";cpp.write_text(reducer_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
reader=native_ref[native_ref.index("Inventory TESObjectREFR::GetInventory(std::function"):native_ref.index("Inventory TESObjectREFR::GetArmor()")]
assert "int64_t remainder = pGameEntry->count;" in reader
assert "AppendNativeInventoryCount(inventory,entry,pGameEntry->count)" in reader
assert "remainder -= innerEntry.Count;" in reader
assert "MergeNativeInventoryChanges(inventory,extraInventory);" in reader
print("PASS native inventory reducer: duplicate base rows, signed change, split quantities, distinct extra/quest/unknown rows")


# QA-01 F: execute actual targeted trade readback and native escrow
# transfer with modeled native state. Uncertain reads cannot authorize
# an additional debit or a receipt. A confirmed partial transfer survives.
trade_count=trade_source[trade_source.index("std::optional<int64_t> KnownTradeCount("):trade_source.index("struct Exact")]
move_escrow=trade_source[trade_source.index("int32_t MoveEscrow("):trade_source.index("int32_t Credit(")]
trade_readback_test=r"""
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>
#include <functional>
struct GameId{uint32_t BaseId{},ModId{};bool operator==(const GameId&)const=default;};
struct Inventory{
 struct Entry{
  GameId BaseId{};int Count{};bool IsQuestItem{},worn{},known=true;unsigned variant{};
  bool CanBeMerged(const Entry& e)const{return BaseId==e.BaseId&&variant==e.variant&&worn==e.worn&&IsQuestItem==e.IsQuestItem&&known&&e.known;}
 };
 std::vector<Entry> Entries;
};
bool ComparableSharedItem(const Inventory::Entry& e,bool allowWorn){return e.BaseId.BaseId&&e.known&&(allowWorn||!e.worn);}
struct TESForm{uint32_t formID=7;static TESForm* GetById(uint32_t);};
struct TESBoundObject:TESForm{};
TESBoundObject base;
TESForm* TESForm::GetById(uint32_t form){return form==7?&base:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Mods{uint32_t GetGameId(const GameId& id){return id.BaseId;}};
struct World{Mods mods;static World& Get(){static World w;return w;}Mods& GetModSystem(){return mods;}};
TESForm* ResolveTradeForm(Mods& mods,const GameId& id){return TESForm::GetById(mods.GetGameId(id));}
bool ResolveItem(const Inventory::Entry& e){return e.BaseId.BaseId==7&&e.Count>0;}
enum class ITEM_REMOVE_REASON{kStoreInContainer,kRemove};
struct TESObjectREFR{
 Inventory stock;int calls{};int failAt{};
 Inventory GetInventory(std::function<bool(TESForm&)> filter){assert(filter(base));return stock;}
 void RemoveItem(TESBoundObject*,int n,ITEM_REMOVE_REASON,void*,TESObjectREFR* dest){
  ++calls;stock.Entries[0].Count-=n;
  if(!stock.Entries[0].Count)stock.Entries.clear();
  if(dest){
   if(dest->stock.Entries.empty())dest->stock.Entries.push_back({{7,0},n});
   else dest->stock.Entries[0].Count+=n;
  }
  if(calls==failAt)stock.Entries.push_back({{},1});
 }
};
TESObjectREFR escrow;
TESObjectREFR* Escrow(){return &escrow;}
struct Exact{void* List{};int Count{};};
std::optional<Exact> FindExact(TESObjectREFR& r,TESBoundObject*,const Inventory::Entry& item){
 if(r.stock.Entries.empty())return {};
 return Exact{nullptr,item.Count>1?1:item.Count};
}
struct ScopedInventoryOverride{~ScopedInventoryOverride(){}};
"""+trade_count+move_escrow+r"""
int main(){
 Inventory::Entry key{{7,0},3},plain=key;
 Inventory inv;assert(KnownTradeCount(inv,key)==0);
 inv.Entries={plain,plain};assert(KnownTradeCount(inv,key)==6);
 auto variant=plain;variant.variant=1;
 auto worn=plain;worn.worn=true;
 auto quest=plain;quest.IsQuestItem=true;
 inv.Entries={plain,variant,worn,quest};assert(KnownTradeCount(inv,key)==3);
 inv.Entries.push_back({{},1});assert(!KnownTradeCount(inv,key));
 inv.Entries={plain};inv.Entries[0].Count=-1;assert(!KnownTradeCount(inv,key));
 inv.Entries={plain};inv.Entries[0].known=false;assert(!KnownTradeCount(inv,key));
 inv.Entries={plain};inv.Entries[0].BaseId={8,0};assert(!KnownTradeCount(inv,key));
 TESObjectREFR dest;
 escrow.stock.Entries={plain,{{},1}};
 assert(MoveEscrow(key,nullptr)==0&&escrow.calls==0);
 escrow.stock.Entries={plain};dest.stock.Entries={{{},1}};
 assert(MoveEscrow(key,&dest)==0&&escrow.calls==0);
 dest.stock.Entries.clear();escrow.failAt=2;
 assert(MoveEscrow(key,&dest)==1&&escrow.calls==2);
 assert(dest.stock.Entries[0].Count==2); // second result uncertain, never grant it again
 escrow={};escrow.stock.Entries={plain};dest={};
 assert(MoveEscrow(key,&dest)==3&&escrow.calls==3);
 assert(dest.stock.Entries[0].Count==3&&escrow.stock.Entries.empty());
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"trade_readback.cpp";cpp.write_text(trade_readback_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
credit=trade_source[trade_source.index("int32_t Credit("):trade_source.index("int32_t ConsumeHealing(")]
heal=trade_source[trade_source.index("int32_t ConsumeHealing("):trade_source.index("bool RefreshDisplay(")]
deposit=trade_source[trade_source.index("bool InterceptRemove("):trade_source.index("bool TryActivate(")]
assert credit.index("if(!before)return 0;")<credit.index("GetExtraDataFromItem(")
assert credit.index("if(!after)return 0;")<credit.index("const auto credited=")
assert heal.index("if(!before||")<heal.index("AddObjectToContainer(")
assert heal.index("if(!afterDrink)break;")<heal.index("player.RemoveItem(")
assert deposit.index("if(!before||!old||")<deposit.index("player->RemoveItem(")
assert deposit.index("if(!after||!stored)")<deposit.index("Send({Deposit,")
trade_server=(root/"server/Services/TradeService.cpp").read_text()
assert trade_server.index("if(applied!=e.Item.Count){Finish(existing);return;}")<trade_server.index("s.Pending.push_back({who,e.Item});")
print("PASS trade native readback: unknown differs from known empty, partial/failed movement and receipt admission")


# QA-01 F: verify actual escrow return admission with the native
# empty-base list modeled. Missing data after observed stock is not a
# successful transfer; retain initial uninitialized-base compatibility.
return_helpers=trade_source[trade_source.index("enum class EscrowRead"):trade_source.index("void PublishPlayerInventory(World& world,PlayerCharacter& player);")]
return_test=r"""
#include <cassert>
#include <vector>
struct Form{};
struct Row{Form* form{};int count{};};
struct Changes{std::vector<Row*>* entries{};};
struct TESObjectREFR{Changes* changes{};Changes* GetContainerChanges(){return changes;}};
"""+return_helpers+r"""
int main(){
 TESObjectREFR ref;
 assert(ReadEscrow(ref)==EscrowRead::Unavailable);
 Changes changes;ref.changes=&changes;
 assert(ReadEscrow(ref)==EscrowRead::Unavailable);
 std::vector<Row*> entries;changes.entries=&entries;
 assert(ReadEscrow(ref)==EscrowRead::Empty);
 Form form;Row row{&form,2};entries.push_back(&row);
 auto before=ReadEscrow(ref);assert(before==EscrowRead::Nonempty);
 assert(!ReturnConfirmed(before,ReadEscrow(ref)));
 ref.changes=nullptr;
 assert(!ReturnConfirmed(before,ReadEscrow(ref)));
 ref.changes=&changes;row.count=0;
 assert(ReturnConfirmed(before,ReadEscrow(ref)));
 row.form=nullptr;assert(ReadEscrow(ref)==EscrowRead::Nonempty);
 assert(ReturnConfirmed(EscrowRead::Unavailable,EscrowRead::Unavailable));
 assert(!ReturnConfirmed(EscrowRead::Unavailable,EscrowRead::Nonempty));
 assert(!ReturnConfirmed(EscrowRead::Empty,EscrowRead::Unavailable));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"escrow_return.cpp";cpp.write_text(return_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
return_path=trade_source[trade_source.index("ReturnResult ReturnEscrow("):trade_source.index("using Clock=std::chrono::steady_clock;")]
assert return_path.index("ScopedInventoryOverride inventory;")<return_path.index("transfer(escrow,player,true,true);")
assert return_path.index("transfer(escrow,player,true,true);")<return_path.index("PublishPlayerInventory(world,*player);")
assert return_path.index("ReadEscrow(*escrow);",return_path.index("transfer(escrow,player,true,true);"))<return_path.index("if(!ReturnConfirmed(before,after))")
publish=trade_source[trade_source.index("void PublishPlayerInventory(World& world,PlayerCharacter& player)\n{"):trade_source.index("bool ReadyPlayer()")]
assert publish.index("if(!changes||!changes->entries)return;")<publish.index("player.GetActorInventory()")
assert publish.index("if(!observed||!observed->entries)return;")<publish.index("Send(request);")
assert "n=ConsumeHealing(*player,item);" in trade_source and "PublishPlayerInventory(world,*player);\n            trade.AwaitingResult=true;" in trade_source
print("PASS escrow return evidence and actual post-transfer player snapshot routing")
