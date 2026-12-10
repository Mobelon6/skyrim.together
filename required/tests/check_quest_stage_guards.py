"""Run the production held-stage and scene-wait decisions against engine fixtures."""
from pathlib import Path
import subprocess
import sys
import tempfile

client = Path(sys.argv[1]) / "Code/client"
source = (client / "Services/Generic/QuestService.cpp").read_text()
def body(start, end):
    return source[source.index(start):source.index(end, source.index(start))]

fixture = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
using StageClock = std::chrono::steady_clock;
struct PlayerCharacter {
    static inline PlayerCharacter* current{};
    static PlayerCharacter* Get() { return current; }
};
struct TESQuest {
    unsigned formID{1}, currentInstanceID{5};
    PlayerCharacter* alias{};
    auto* GetAliasedRef(unsigned) { return alias; }
};
struct BGSSceneAction {
    enum class Type { kDialogue };
    unsigned actorId{};
    bool IsInPhase(unsigned) { return true; }
    Type GetType() { return Type::kDialogue; }
    bool IsComplete() { return false; }
    bool Loops() { return false; }
};
struct BGSScene { std::vector<BGSSceneAction*> actions; TESQuest* owningQuest; };
struct HeldStages {
    std::vector<uint16_t> Stages, PendingItems;
    unsigned Instance{}, WorldTicket{};
    std::string Targets;
    StageClock::time_point Deadline{};
};
struct World { auto& GetRunner(){return *this;} unsigned WorldTicket(){return 1;} };
struct QuestService {
    std::map<unsigned,HeldStages> m_heldStages;
    World m_world;
    void HoldStage(TESQuest*,uint16_t) noexcept;
};
bool IsRepeatQuest(TESQuest*) { return false; }
std::string CaptureRepeatTargets(World&,TESQuest*) { return {}; }
namespace spdlog { template<class... A> void warn(A&&...){} }
namespace fmt { template<class... A> int format(A&&...){return 0;} }
namespace RuntimeDiagnostics { template<class F> void RecordLazy(const char*,F){} }
"""
fixture += body("static bool IsPhaseWaitingOnConditions(BGSScene* apScene, uint32_t aPhaseIndex) noexcept\n{", "// Whether a phase the playing scenes")
fixture += body("static void AbandonMirrorChain(TESQuest* quest", "static void AdvanceHeldFront")
fixture += r"""
int main() {
    PlayerCharacter player;
    TESQuest quest;
    BGSSceneAction line;
    BGSScene scene{{&line}, &quest};
    assert(!IsPhaseWaitingOnConditions(&scene, 0));
    PlayerCharacter::current = &player;
    assert(!IsPhaseWaitingOnConditions(&scene, 0));
    quest.alias = &player;
    assert(IsPhaseWaitingOnConditions(&scene, 0));
    QuestService service;
    for (unsigned stage=1; stage<=64; ++stage) service.HoldStage(&quest,stage);
    auto& held=service.m_heldStages.at(1);
    auto original=held.Stages;
    held.PendingItems={3};
    auto deadline=held.Deadline;
    service.HoldStage(&quest,12);
    assert(held.Stages==original && held.PendingItems.size()==1 && held.Deadline==deadline);
    service.HoldStage(&quest,65);
    assert(held.Stages.empty() && held.PendingItems.empty());
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp = Path(work) / "quest.cpp"
    cpp.write_text(fixture)
    exe = cpp.with_suffix("")
    subprocess.run(["g++", "-std=c++20", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS scene player identity and duplicate stage at queue limit")
