"""Verify network isolation and native escape from a historical copied CELL."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(sys.argv[1]) / 'Code'
source = (root / 'client/Services/Generic/PartyHome.cpp').read_text()
routes = source.split('namespace HomeInstance\n', 1)[1].split('\nnamespace\n{', 1)[0]
prepare = source[source.index('void HomeInstance::Prepare('):]
reference = (root / 'client/Games/Skyrim/TESObjectREFR.cpp').read_text()
exit_start = reference.index('static bool IsLegacyHomeExit(')
activate_start = reference.index('bool TP_MAKE_THISCALL(HookActivate,', exit_start)
native_exit = reference[exit_start:activate_start]
activate = reference[activate_start:reference.index('void TP_MAKE_THISCALL(HookAddInventoryItem,', activate_start)]
legacy_path = activate[activate.index('    if (apActivator && apActivator==PlayerCharacter::Get()'):activate.index('    if (HomePlacementClient::LegacyBlocked')]
assert 'IsLegacyHomeExit(apThis,apActivator)' in legacy_path
assert 'ScopedActivateOverride' in legacy_path and 'ScopedInventoryOverride' in legacy_path
assert 'return TiltedPhoques::ThisCall(RealActivate,' in legacy_path
assert 'ActivateEvent' not in legacy_path
assert activate.index(legacy_path) < activate.index('service.TryTrade(apThis->formID)')

fixture = r'''
#include <atomic>
#include <cassert>
#include "HomeRegistry.h"
#include "HomeInstance.h"
std::atomic_uint64_t activeHomeRoute{};
struct Transport
{
    bool Online{true};
    uint32_t Player{};
    bool IsOnline() const { return Online; }
    uint32_t GetLocalPlayerId() const { return Player; }
};
struct World
{
    Transport Connection;
    Transport& GetTransport() { return Connection; }
};
struct TESObjectCELL { uint32_t formID; };
constexpr uint32_t oldCopy=0x07000900, copiedDoor=0x07000A00;
bool HomeInstance::ProjectionForm(uint32_t form) noexcept {return form==oldCopy || form==copiedDoor;}
enum class FormType { Door, Container };
enum class ExtraDataType { Teleport };
struct BaseForm { FormType formType; };
struct Extras
{
    bool Teleport{};
    const void* GetByType(ExtraDataType) const { return Teleport?this:nullptr; }
};
struct TESObjectREFR
{
    uint32_t formID{};
    TESObjectCELL* Cell{};
    const BaseForm* baseForm{};
    const Extras* Extra{};
    TESObjectCELL* GetParentCellEx() const { return Cell; }
    const Extras* GetExtraDataList() const { return Extra; }
};
''' + 'namespace HomeInstance\n' + routes + prepare + native_exit + r'''
int main()
{
    World world;
    TESObjectCELL copy{oldCopy}, ordinary{50};
    const BaseForm doorBase{FormType::Door}, chestBase{FormType::Container};
    const Extras withTeleport{true}, withoutTeleport{false};
    TESObjectREFR player{0x14,&copy};
    TESObjectREFR exit{copiedDoor,&copy,&doorBase,&withTeleport};
    assert(IsLegacyHomeExit(&exit,&player));
    exit.Extra=&withoutTeleport; assert(!IsLegacyHomeExit(&exit,&player));
    exit.Extra=nullptr; assert(!IsLegacyHomeExit(&exit,&player));
    exit.Extra=&withTeleport;
    exit.baseForm=&chestBase; assert(!IsLegacyHomeExit(&exit,&player));
    exit.baseForm=&doorBase;
    exit.formID=55; assert(!IsLegacyHomeExit(&exit,&player));
    exit.formID=copiedDoor;
    exit.Cell=&ordinary; assert(!IsLegacyHomeExit(&exit,&player));
    player.Cell=&ordinary; assert(!IsLegacyHomeExit(&exit,&player));

    uint32_t mod{}, base{};
    HomeInstance::Prepare(world,&ordinary);
    assert(!HomeInstance::Encode(ordinary.formID,mod,base));
    HomeInstance::Prepare(world,&copy);
    assert(HomeInstance::PrivateCell(oldCopy));
    assert(HomeInstance::Encode(oldCopy,mod,base));
    assert(mod==HomeRegistry::PendingPrefix && base==oldCopy);
    assert(HomeInstance::Decode(mod,base)==oldCopy && !HomeInstance::Foreign(mod));
    assert(!HomeInstance::Decode(mod,base+1));
    assert(!HomeInstance::Decode(HomeRegistry::ScopePrefix|4,base));
    world.Connection.Player=2;
    HomeInstance::Prepare(world,&copy);
    assert(HomeInstance::Foreign(mod) && !HomeInstance::Decode(mod,base));
    assert(HomeInstance::Encode(oldCopy,mod,base) && mod==(HomeRegistry::PendingPrefix|2));
    world.Connection.Online=false;
    HomeInstance::Prepare(world,&copy);
    assert(!HomeInstance::Encode(oldCopy,mod,base));
    world.Connection.Online=true;
    world.Connection.Player=65536;
    HomeInstance::Prepare(world,&copy);
    assert(!HomeInstance::Encode(oldCopy,mod,base));
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'rooms'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I', str(root / 'common'), '-I', str(root / 'client/Services'),
                    '-x', 'c++', '-', '-o', str(exe)], input=fixture,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print('PASS quarantine for historical copied cells, connection changes, offline loads and local escape through a teleport door')
