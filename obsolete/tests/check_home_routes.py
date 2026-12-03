"""Verify that an old copied CELL can only receive this connection's pending scope."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(sys.argv[1]) / 'Code'
source = (root / 'client/Services/Generic/PartyHome.cpp').read_text()
routes = source.split('namespace HomeInstance\n', 1)[1].split('\nnamespace\n{', 1)[0]
prepare = source[source.index('void HomeInstance::Prepare('):]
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
constexpr uint32_t oldCopy=0x07000900;
bool HomeInstance::ProjectionForm(uint32_t form) noexcept {return form==oldCopy;}
''' + 'namespace HomeInstance\n' + routes + prepare + r'''
int main()
{
    World world;
    TESObjectCELL copy{oldCopy}, ordinary{50};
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
print('PASS quarantine for historical copied cells, connection changes and offline loads')
