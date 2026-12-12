"""Exercise production activation identity snapshot and lookup, not a pointer-lifetime model."""
from pathlib import Path
import subprocess
import sys
import tempfile

root=Path(sys.argv[1])/"Code/client"
header=(root/"Events/ActivateEvent.h").read_text()
source=(root/"Games/Skyrim/TESObjectREFR.cpp").read_text()
begin=source.index("ActivateEvent::ActivateEvent(")
end=source.index("bool TP_MAKE_THISCALL(HookActivate,",begin)
impl=source[begin:end]
hook=source[end:source.index("\nnamespace\n{",end)]
assert hook.index("runner.WorldTicket()")<hook.index("apThis->GetOpenState()")<hook.index("runner.TriggerAt(ticket,")
runner=(root/"Services/RunnerService.h").read_text()
assert "if (!m_epoch.Allows(ticket)) return;" in runner
assert "if (m_epoch.Allows(ticket)) m_dispatcher.trigger" in runner
obj=(root/"Services/Generic/ObjectService.cpp").read_text()
handler=obj[obj.index("void ObjectService::OnActivate(const ActivateEvent&"):obj.index("void ObjectService::OnActivateNotify(")]
assert "acEvent.pObject" not in handler and "acEvent.pActivator" not in handler
fixture=r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <type_traits>
struct TESObjectREFR{
    enum OpenState:uint8_t{kNone,kOpen,kOpening,kClosed,kClosing};
    uint32_t formID{},handleValue{};
    bool deleted{};
    virtual ~TESObjectREFR()=default;
    struct Handle {struct {uint32_t iBits;} handle;};
    Handle GetHandle()const noexcept{return {{handleValue}};}
    bool IsDeleted()const{return deleted;}
    static inline uint32_t nullHandle=0xffffffff;
    static inline std::map<uint32_t,TESObjectREFR*> refs;
    static uint32_t* GetNullHandle(){return &nullHandle;}
    static TESObjectREFR* GetByHandle(uint32_t h){auto i=refs.find(h);return i==refs.end()?nullptr:i->second;}
};
struct Actor:TESObjectREFR{};
struct TESBoundObject{uint32_t formID{};};
template<class T>T* Cast(TESObjectREFR* ref){return dynamic_cast<T*>(ref);}
""" + header.replace("#pragma once","") + impl + r"""
int main(){
    static_assert(std::is_trivially_copyable_v<ActivateEvent>);
    auto* original=new TESObjectREFR;
    original->formID=100;original->handleValue=10;
    Actor actor;actor.formID=200;actor.handleValue=20;
    TESBoundObject item{300};
    TESObjectREFR::refs={{10,original},{20,&actor}};
    ActivateEvent event(original,&actor,&item,2,true,7,TESObjectREFR::kClosed);
    assert(event.ResolveObject()==original&&event.ResolveActivator()==&actor);
    assert(event.ItemId==300&&event.Count==2&&event.DefaultProcessing&&event.Unk1==7&&
        event.PreActivationOpenState==TESObjectREFR::kClosed&&!event.ActivateFlag);
    TESObjectREFR::refs.erase(10);delete original;
    assert(!event.ResolveObject()&&event.ResolveActivator()==&actor);
    TESObjectREFR other;other.formID=101;other.handleValue=10;
    TESObjectREFR::refs[10]=&other;
    assert(!event.ResolveObject());
    other.formID=100;other.deleted=true;assert(!event.ResolveObject());
    other.deleted=false;assert(event.ResolveObject()==&other);
    other.formID=200;TESObjectREFR::refs[20]=&other;
    assert(!event.ResolveActivator());
    ActivateEvent missing(nullptr,nullptr,nullptr,1,false,0,TESObjectREFR::kNone);
    assert(!missing.ResolveObject()&&!missing.ResolveActivator()&&!missing.ItemId);
    other.handleValue=TESObjectREFR::nullHandle;
    ActivateEvent invalid(&other,&actor,nullptr,1,false,0,TESObjectREFR::kNone);
    assert(!invalid.ResolveObject());
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"activation.cpp";src.write_text(fixture)
    exe=Path(d)/"activation"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS activation snapshot: live, removed, wrong identity, deleted, wrong actor type, invalid handle")


# The upstream spell-cast event used to retain an ActorMagicCaster* until
# RunnerService drained it. Exercise the new production snapshot/lookup.
spellHeader=(root/"Events/SpellCastEvent.h").read_text()
spellSource=(root/"Games/Skyrim/Magic/ActorMagicCaster.cpp").read_text()
spellImpl=spellSource[spellSource.index("SpellCastEvent::SpellCastEvent("):spellSource.index("void TP_MAKE_THISCALL(HookSpellCast,")]
spellHook=spellSource[spellSource.index("void TP_MAKE_THISCALL(HookSpellCast,"):spellSource.index("static TiltedPhoques::Initializer")]
assert spellHook.index("WorldTicket()")<spellHook.index("TriggerAt(ticket,SpellCastEvent")<spellHook.index("ThisCall(RealSpellCast")
magic=(root/"Services/Generic/MagicService.cpp").read_text()
handler=magic[magic.index("void MagicService::OnSpellCastEvent("):magic.index("void MagicService::OnNotifySpellCast(")]
assert "acEvent.ResolveCaster()" in handler and "acEvent.pCaster" not in handler
assert "request.CastingSource = acEvent.CastingSource;" in handler
assert "request.IsDualCasting = acEvent.IsDualCasting;" in handler
# Reuse exactly the native handle stubs from the activation fixture.
code=fixture[:fixture.index("struct ActivateEvent")] + r"""
struct ActorMagicCaster {
    Actor* pCasterActor{};
    int32_t source{};
    bool dual{};
    int32_t GetCastingSource(){return source;}
    bool GetIsDualCasting(){return dual;}
};
""" + spellHeader.replace("#pragma once","") + spellImpl + r"""
int main(){
    static_assert(std::is_trivially_copyable_v<SpellCastEvent>);
    auto* actor=new Actor;
    actor->formID=100;actor->handleValue=10;
    auto* caster=new ActorMagicCaster{actor,2,true};
    TESObjectREFR::refs[10]=actor;
    SpellCastEvent event(caster,200,300);
    caster->source=1;caster->dual=false;
    delete caster;
    assert(event.ResolveCaster()==actor&&event.CasterFormID==100);
    assert(event.SpellId==200&&event.DesiredTargetID==300&&event.CastingSource==2&&event.IsDualCasting);
    TESObjectREFR::refs.erase(10);delete actor;
    assert(!event.ResolveCaster());
    Actor replacement;replacement.formID=101;replacement.handleValue=10;
    TESObjectREFR::refs[10]=&replacement;
    assert(!event.ResolveCaster());
    replacement.formID=100;replacement.deleted=true;
    assert(!event.ResolveCaster());
    TESObjectREFR nonActor;nonActor.formID=100;
    TESObjectREFR::refs[10]=&nonActor;
    assert(!event.ResolveCaster());
    SpellCastEvent missing(nullptr,1,2);
    assert(!missing.ResolveCaster());
}
"""
# The activation header prefix includes a forward declaration/comment;
# it contains no incomplete definition before 'struct ActivateEvent'.
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"spell.cpp";src.write_text(code)
    exe=Path(d)/"spell"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS spell cast snapshot: original casting state, expired caster, missing/reused/deleted/wrong-type actor")

# Execute the actual post-admission activation and release paths. Native
# activation can delete the reference, or enter another world synchronously.
server=(root.parent/"server/Services/ObjectService.cpp").read_text()
start=obj[obj.index("void ObjectService::StartWorkbench("):obj.index("void ObjectService::OnWorkbenchReply(")]
release=obj[obj.index("void ObjectService::ReleaseWorkbench("):obj.index("void ObjectService::StartWorkbench(")]
update=obj[obj.index("void ObjectService::UpdateWorkbench("):obj.index("void ObjectService::ObserveLocalCell(")]
reply=obj[obj.index("void ObjectService::OnWorkbenchReply("):obj.index("void ObjectService::UpdateWorkbench(")]
bench=(root/"Services/ObjectService.h").read_text()
test=fixture[:fixture.index("int main()")].replace("    bool deleted{};", """
    bool deleted{};
    bool Activate(TESObjectREFR*,uint8_t,void*,int,bool);
""")+r"""
#include <chrono>
#include <string>
using GameId=unsigned;
struct ActivateRequest {unsigned Id,CellId,WorkbenchOp,WorkbenchNonce;enum{ReleaseWorkbench=1};};
struct NotifyActivate {unsigned Id,WorkbenchNonce,WorkbenchOp;enum{WorkbenchBusy=1,WorkbenchGranted=2};};
namespace Utils{void ShowHudMessage(const char*){}}
struct {
 unsigned epoch=1;
 auto& GetRunner(){return *this;}
 unsigned WorldTicket(){return epoch;}
 bool AllowsWorldTicket(unsigned t){return epoch==t;}
} m_world;
int mode=0,nativeCalls=0,relayed=0;
bool TESObjectREFR::Activate(TESObjectREFR*,uint8_t,void*,int,bool){
 ++nativeCalls;
 if(mode==1){refs.erase(handleValue);delete this;}
 if(mode==2)++m_world.epoch;
 return mode!=3;
}
struct {
 bool online=true,ok=false;
 unsigned calls=0;
 bool IsOnline(){return online;}
 bool Send(const ActivateRequest& r){assert(r.WorkbenchNonce==7);++calls;return ok;}
} m_transport;
struct ObjectService {
""" + bench[bench.index("    struct WorkbenchUse"):bench.index("    uint32_t m_pendingLocalCell")] + r"""
 void OnActivate(const ActivateEvent& e){if(e.ResolveObject()&&e.ResolveActivator())++relayed;}
 void ReleaseWorkbench() noexcept;
 void OnWorkbenchReply(const NotifyActivate&) noexcept;
 void StartWorkbench(bool coordinated) noexcept{
    auto* ref=TESObjectREFR::GetByHandle(10);
    auto* player=Cast<Actor>(TESObjectREFR::GetByHandle(20));
""" + start[start.index("    const auto use="):]+r"""
 void Update(){
""" + update[update.index("    if (!m_workbench.Nonce)"):update.index("    auto* player")]+r"""
    assert(false);
 }
};
""" + release+reply+r"""
void respond(bool busy,bool accepted){
 std::map<unsigned,int> m_workbenches{{1,2}};
 struct {unsigned Id=1;} request;
 struct Sender {bool accepted;bool Send(int){return accepted;}} peer{accepted};
 auto* sender=&peer; int reply=1;
""" + server[server.index("        if (!sender->Send(reply) && !busy)"):server.index("        return; // reservation packets")]+r"""
 assert(m_workbenches.size()==unsigned(busy||accepted));
}
int main(){
 Actor player;player.formID=200;player.handleValue=20;TESObjectREFR::refs[20]=&player;
 for(mode=0;mode<=3;++mode){
    ObjectService svc;svc.m_workbench.Nonce=7;
    auto* ref=new TESObjectREFR;ref->formID=100;ref->handleValue=10;TESObjectREFR::refs[10]=ref;
    svc.StartWorkbench(true);
    assert(relayed==1&&nativeCalls==mode+1);
    if(mode!=1)delete ref;
    if(mode==3){
      assert(svc.m_workbench.Releasing&&m_transport.calls==1);
      svc.m_workbench.Started=false; // timeout before grant
      TESObjectREFR::refs.erase(10);
      svc.OnWorkbenchReply({0,7,NotifyActivate::WorkbenchGranted});
      assert(nativeCalls==4);
      svc.Update();assert(m_transport.calls==1);
      m_transport.ok=true;svc.m_workbench.Deadline={};svc.Update();
      assert(m_transport.calls==2&&!svc.m_workbench.Nonce);
    }
 }
 respond(true,false);respond(false,false);respond(false,true);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"bench.cpp";src.write_text(test)
    exe=Path(d)/"bench"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined,address","-no-pie",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS workbench reference deletion, world replacement, refused grant, busy and release retry")

identity=source[source.index('struct ContainerIdentity'):source.index('struct ContainerCountObservation')]
publish=source[source.index('    void Publish(bool added'):source.index('    void PublishDelta(bool added')]
assert publish.index('Identity.Current')<publish.index('PublishDelta(')<publish.index('TriggerAt(Identity.Ticket')
test=r"""
#include <cassert>
#include <cstdint>
#include <map>
struct TESForm{
 uint32_t formID;
 static inline std::map<uint32_t,TESForm*> forms;
 static TESForm* GetById(uint32_t id){return forms[id];}
};
struct TESObjectREFR:TESForm{bool deleted=false;bool IsDeleted(){return deleted;}};
struct TESBoundObject:TESForm{};
struct World{
 static bool Exists(){return true;}
 static World& Get(){static World w;return w;}
 World& GetRunner(){return *this;}
 uint64_t epoch=1;
 uint64_t WorldTicket(){return epoch;}
 bool AllowsWorldTicket(uint64_t t){return epoch==t;}
};
""" + identity + r"""
int main(){
 auto* ref=new TESObjectREFR{{10}};
 TESBoundObject item{{20}},other{{20}};
 TESForm::forms={{10,ref},{20,&item}};
 ContainerIdentity id;id.Capture(ref,&item);
 assert(id.Current(ref,&item));
 TESForm::forms[20]=&other;assert(!id.Current(ref,&item));TESForm::forms[20]=&item;
 ref->deleted=true;assert(!id.Current(ref,&item));ref->deleted=false;
 ++World::Get().epoch;assert(!id.Current(ref,&item));
 id.Capture(ref,&item);
 TESForm::forms.erase(10);delete ref;
 assert(!id.Current(ref,&item));
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"container.cpp";src.write_text(test)
    exe=Path(d)/"container"
    subprocess.run(["g++","-std=c++20","-fsanitize=undefined,address","-no-pie",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS observed container removal, deleted flag, item replacement and world change")

# The ordinary pickup must not borrow a consumed reference on the runner.
pick=(root/"Games/Skyrim/Actor.cpp").read_text().split("// Ordinary placed items",1)[1].split("// A native solo pickup",1)[0]
assert pick.index("GetServerModId(apObject->formID") < pick.index("ThisCall(RealPickUpObject") < pick.index("credit<=0") < pick.index("Send(notice)")
assert "apObject" not in pick.split("ThisCall(RealPickUpObject",1)[1].split(";",1)[1]
assert "!placedPickup" in source and "AllowsWorldTicket(ticket)" in pick
guard=source[source.index("if (aVariables.Booleans.size()!="):source.index("// Never write into a variable")]
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"graph.cpp"
    src.write_text("""
#include <cassert>
#include <vector>
struct Sample { std::vector<int> Booleans,Floats,Integers; };
struct Layout { std::vector<int> BooleanLookUpTable,FloatLookupTable,IntegerLookupTable; };
int writes=0;
void apply(const Sample& aVariables,const Layout* pDescriptor){
"""+guard+"""
    ++writes;
}
int main(){
    Layout horse{{1,2},{3},{4}};
    apply({},&horse);
    apply({{1},{3},{4}},&horse);
    apply({{1,2},{},{4}},&horse);
    apply({{1,2},{3},{4,5}},&horse);
    assert(writes==0);
    apply({{0,0},{0},{0}},&horse);
    assert(writes==1);
}
""")
    exe=Path(d)/"graph"
    subprocess.run(["g++","-std=c++20",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS placed pickup ordering and missing/mismatched vs complete graph samples")
