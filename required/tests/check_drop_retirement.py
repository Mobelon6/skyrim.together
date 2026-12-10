"""Execute the production retirement path with minimal native API stubs.
The fixture checks result/metadata semantics, not the Skyrim native ABI.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "Code/client/Services/Generic/LiveDropClient.cpp").read_text(encoding="utf-8")
identity = source[source.index("bool MatchesIdentity("):source.index("uint32_t Count(")]
binding = source[source.index("bool MatchesBinding("):source.index("bool BindSaved(")]
retire = source[source.index("enum class Applied"):source.index("std::optional<Stack> FindStack(")]
fixture = r"""
#include <cassert>
#include <cstdint>
#include <climits>
#include <map>
#include <mutex>
struct Base {uint32_t formID=7;};
struct Cell {uint32_t formID=9;bool IsAttached() const{return true;}};
enum class ExtraDataType{Count};
struct ExtraCount{int16_t count=3;};
struct Extra {int lock{};ExtraCount entry;void* GetByType(ExtraDataType){return &entry;}};
struct BSWriteLockGuard {explicit BSWriteLockGuard(int&){}};
struct ScopedExtraDataOverride {~ScopedExtraDataOverride(){}};
struct ScopedInventoryOverride {~ScopedInventoryOverride(){}};
struct TESObjectREFR {
    uint32_t formID=0xff000001; Base* baseForm{}; Cell* cell{};
    bool deleted{},disabled{},disableWorks=true,deleteWorks=true,loading{},protectedItem{};
    unsigned disableCalls{},deleteCalls{},changes{};
    Extra extra;
    static inline TESObjectREFR* byHandle{};
    static TESObjectREFR* GetByHandle(uint32_t h){return h==1?byHandle:nullptr;}
    bool IsTemporary()const{return formID>=0xff000000;}
    bool IsDeleted()const{return deleted;}
    bool IsDisabled()const{return disabled;}
    bool IsStillLoading()const{return loading;}
    Cell* GetParentCellEx(){return cell;}
    Extra* GetExtraDataList(){return &extra;}
    void DisableImpl(){++disableCalls;if(disableWorks)disabled=true;}
    bool MarkChanged(uint32_t){++changes;return true;}
};
struct TESForm { static inline TESObjectREFR* byId{}; static TESObjectREFR* GetById(uint32_t id){return byId&&byId->formID==id?byId:nullptr;} };
template<class T>T* Cast(TESObjectREFR* r){return r;}
struct Stack{struct {uint32_t Remaining=3;} Wire;uint32_t Handle=1,Form=0xff000001,Base=7,Count=3;};
struct DropBinding{uint32_t Form=0xff000001,Base=7,Cell=9,Count=3,Target=UINT32_MAX;};
struct PapyrusService { bool available{};bool Get(const char*,const char*){return available;} };
struct World { PapyrusService service;static World& Get(){static World w;return w;}World& ctx(){return *this;}template<class T>T& at(){return service;} };
struct GameVM {void* virtualMachine{};static inline GameVM* current{};static GameVM* Get(){return current;}};
template<class R,class T>struct PapyrusFunction {explicit PapyrusFunction(bool b){assert(b);}void operator()(T* r){++r->deleteCalls;if(r->deleteWorks)r->deleted=true;}};
uint32_t Count(TESObjectREFR* r){return static_cast<uint32_t>(r->extra.entry.count);}
bool Protected(TESObjectREFR* r){return r->protectedItem;}
std::mutex guard;
std::map<uint64_t,Stack> stacks;
std::map<uint64_t,bool> restoredReports;
unsigned bindingUpdates{};
uint32_t savedCount=3;
void UpdateBindingCount(uint32_t,uint64_t,uint32_t count){++bindingUpdates;savedCount=count;}
namespace spdlog {template<class...Args>void debug(Args...){}}
"""
main = r"""
int main(){
    Base base; Cell cell;TESObjectREFR r; r.baseForm=&base;r.cell=&cell;
    TESObjectREFR::byHandle=&r;TESForm::byId=&r;
    Stack s;DropBinding d;GameVM vm;vm.virtualMachine=&vm;GameVM::current=&vm;
    stacks.emplace(1,s);restoredReports.emplace(1,false);
    auto pending=[&]{assert(stacks.at(1).Count==3&&savedCount==3&&bindingUpdates==0&&restoredReports.contains(1));};
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==0&&r.deleteCalls==0);pending();
    World::Get().service.available=true;vm.virtualMachine=nullptr;
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==0&&r.deleteCalls==0);pending();
    vm.virtualMachine=&vm;r.disableWorks=false;
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==1&&r.deleteCalls==0&&!r.disabled);pending();
    r.disableWorks=true;r.deleteWorks=false;
    assert(Retire(1,0)==Applied::Unavailable&&r.disabled&&!r.deleted&&r.disableCalls==2&&r.deleteCalls==1);pending();
    assert(!MatchesBinding(&r,d));d.Target=0;assert(MatchesBinding(&r,d));
    r.deleteWorks=true;assert(Retire(1,0)==Applied::Done&&r.deleted&&r.disableCalls==2&&r.deleteCalls==2);
    assert(stacks.at(1).Count==0&&savedCount==0&&bindingUpdates==1&&!restoredReports.contains(1));
    assert(!Resolve(s)&&ResolveRetirement(s)==&r);
    assert(Retire(1,0)==Applied::Done&&r.deleteCalls==2&&bindingUpdates==1);
    // Exact deleted identity can confirm a previous attempt after handle loss.
    TESObjectREFR::byHandle=nullptr;assert(ResolveRetirement(s)==&r);
    stacks.at(1)=s;assert(Retire(1,0)==Applied::Done&&r.deleteCalls==2);
    r.deleted=false;assert(!ResolveRetirement(s));
    stacks.at(1)=s;savedCount=3;
    assert(Retire(1,0)==Applied::Unavailable&&savedCount==3);
    TESObjectREFR::byHandle=&r; r.formID=0xff000002;assert(!ResolveRetirement(s));
    assert(Retire(1,0)==Applied::Unavailable&&savedCount==3);
    r.formID=s.Form;r.disabled=false;
    r.protectedItem=true;assert(Retire(1,0)==Applied::Conflict&&savedCount==3);
    r.protectedItem=false;
    assert(Retire(1,2)==Applied::Done&&r.extra.entry.count==2&&r.changes==1&&savedCount==2);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp, "retire.cpp")
    src.write_text(fixture + identity + binding + retire + main, encoding="utf-8")
    exe = Path(tmp, "retire")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS native drop retirement keeps pending identity on missing/unconfirmed result; confirmed and partial paths")
