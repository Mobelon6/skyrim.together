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
