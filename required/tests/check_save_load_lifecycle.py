"""Exercise the actual clean World load boundary with deterministic engine stubs."""
import subprocess, sys, tempfile
from pathlib import Path
root=Path(sys.argv[1])/"Code/client"
world=(root/"World.cpp").read_text()
def function(signature):
    start=world.index(signature)
    i=world.index("{",start)
    depth=1
    j=i+1
    while depth:
        depth+=(world[j]=="{")-(world[j]=="}")
        j+=1
    return world[start:j]+"\n"
engine=(root/"Games/SaveLoad.cpp").read_text()
assert '0x610480' in engine and '0x605F90' in engine and '1.6.1170.0' in engine
assert 'return original(args...);' in engine
assert 'HookSaveRequest' not in engine and 'Campaign' not in engine
assert 'm_world.NoteWorldLoaded();' in (root/"Services/Generic/DiscoveryService.cpp").read_text()
assert world.index('m_lateReset.exchange') < world.index('m_dispatcher.trigger(PreUpdateEvent')
# A network disconnect can invalidate runner tickets without replacing the ESS.
transport=(root/"Services/Generic/TransportService.cpp").read_text()
assert 'm_world.GetRunner().InvalidateWorld();' in transport
assert 'NativeHomePurchase::ClearWorld' not in transport
assert 'NativeHomePurchase::ClearWorld' not in function('void World::ResetWorldTracking()')
assert 'bool m_isDeathSystemEnabled = false;' in (root/"Services/PlayerService.h").read_text()
code=r"""
#include <atomic>
#include <mutex>
#include <thread>
#include <cassert>
#include <cstdint>
#include <Services/SavedInventoryEvidence.h>
#include <Services/NativeHomePurchase.h>
thread_local uint32_t threadId=1;
uint32_t GetCurrentThreadId(){return threadId;}
struct Transport {
    bool suspended{},replaced{};int closes{};
    void SuspendForSaveLoad(){suspended=true;}
    void CloseWorld(bool late=false){assert(suspended);++closes;replaced=late;}
    bool AtTitle(){return suspended;}
};
struct World {
    std::recursive_mutex m_frameMutex;
    std::atomic<unsigned> m_loadDepth{};
    std::atomic<bool> m_lateReset{};
    uint32_t m_gameThreadId=1;
    bool m_inWorldFrame{};
    Transport m_transport;
    int resets{};
    void BeginSaveLoad() noexcept;
    void EndSaveLoad() noexcept;
    void NoteWorldLoaded() noexcept;
    bool IsLoadingSave()const{return m_loadDepth.load()!=0;}
    void ResetWorldTracking(){++resets;}
};
"""
for name in ('void World::BeginSaveLoad()', 'void World::EndSaveLoad()', 'void World::NoteWorldLoaded()'):
    code+=function(name)
code+=r"""
int main(){
    World w;
    SavedInventoryEvidence::Remember(0x1234);
    NativeHomePurchase::PendingWaivers.store(1);
    w.BeginSaveLoad();assert(w.IsLoadingSave()&&w.m_transport.suspended&&w.m_transport.closes==1&&w.resets==1);
    assert(!SavedInventoryEvidence::Known(0x1234));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
    SavedInventoryEvidence::Remember(0x5678);
    NativeHomePurchase::PendingWaivers.store(2);
    w.BeginSaveLoad();w.NoteWorldLoaded();assert(w.m_transport.closes==1&&!w.m_lateReset);
    assert(SavedInventoryEvidence::Known(0x5678));
    assert(NativeHomePurchase::PendingWaivers.load()==2);
    w.EndSaveLoad();assert(w.IsLoadingSave());
    w.EndSaveLoad();assert(!w.IsLoadingSave());
    World worker;
    std::thread loader([&]{threadId=2;worker.BeginSaveLoad();assert(worker.IsLoadingSave());worker.EndSaveLoad();});loader.join();
    assert(worker.m_lateReset&&worker.m_transport.suspended&&!worker.resets&&!worker.m_transport.closes&&!worker.IsLoadingSave());
    assert(!SavedInventoryEvidence::Known(0x5678));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
    World nested;nested.m_inWorldFrame=true;nested.BeginSaveLoad();nested.EndSaveLoad();
    assert(nested.m_lateReset&&!nested.resets&&!nested.m_transport.closes);
    World event;SavedInventoryEvidence::Remember(0x4321);
    NativeHomePurchase::PendingWaivers.store(4);
    event.NoteWorldLoaded();assert(event.m_lateReset&&event.m_transport.suspended);
    assert(!SavedInventoryEvidence::Known(0x4321));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"test.cpp";path.write_text(code)
    exe=Path(tmp)/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(root.resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS early/nested/worker/native-event load boundaries; native load never gated")
