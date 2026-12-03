"""Exercise the remaining prompt for choosing a unique reward recipient."""
from pathlib import Path
import subprocess
import sys
import tempfile

src = Path(sys.argv[1], 'Code/client/Services')
header = (src/'OverlayService.h').read_text()
fields = header[header.index('    struct PendingRewardChoice'):header.index('    struct FavorSettlement')]
text = (src/'Generic/ProgressConsent.cpp').read_text()
implementation = text[text.index('void OverlayService::QueueRewardChoice'):text.index('void OverlayService::UpdateProgress')]
harness = """
#include <algorithm>
#include <cassert>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>
#include <cstdint>
struct Party {bool in=true;bool IsInParty(){return in;}};
struct World {Party p;Party& GetPartyService(){return p;}};
struct UI {void ExecuteAsync(const char*){}void SetUIVisible(bool){}};
struct OverlayService {
    World m_world; UI ui;UI* m_pOverlay=&ui;UI* m_gameOverlayClient=&ui;
    std::map<unsigned,unsigned> m_peaceSession;
    FIELDS
    void QueueRewardChoice(uint32_t,const char*,std::string,std::string,std::function<void(bool)>,std::function<bool()>) noexcept;
    void AnswerProgress(uint32_t,bool) noexcept;
    std::map<unsigned,unsigned> m_favorSettlements;
    void ClearProgress() noexcept;
};
"""
checks = """
int main() {
    OverlayService s;
    bool allowed=true;
    int recipient=0;
    auto reward=[&] {s.QueueRewardChoice(200,"Star","One","Two",[&](bool self){recipient=self?1:2;},[&]{return allowed;});};
    reward();reward();assert(s.m_progress.size()==1);
    auto rewardToken=s.m_progress.front().Token;
    assert(s.m_progress.front().SelfName=="One"&&s.m_progress.front().PeerName=="Two");
    s.AnswerProgress(rewardToken,false);assert(recipient==0);
    s.m_showingProgress=true;s.AnswerProgress(rewardToken+1,false);assert(recipient==0);
    s.m_showingProgress=true;s.AnswerProgress(rewardToken,false);assert(recipient==2&&s.m_progress.empty());
    s.AnswerProgress(rewardToken,true);assert(recipient==2);
    reward();allowed=false;s.m_showingProgress=true;s.AnswerProgress(s.m_progress.front().Token,true);assert(recipient==2);
    allowed=true;reward();s.m_showingProgress=true;s.AnswerProgress(s.m_progress.front().Token,true);assert(recipient==1);
    reward();const auto stale=s.m_progress.front().Token;
    s.ClearProgress();s.AnswerProgress(stale,false);
    assert(recipient==1&&s.m_progress.empty());
    s.m_world.p.in=false;reward();assert(s.m_progress.empty());
}
"""
with tempfile.TemporaryDirectory() as folder:
    exe = Path(folder, "consent")
    subprocess.run(["g++", "-std=c++20", "-x", "c++", "-", "-o", str(exe)], check=True,
                   input=harness.replace("FIELDS", fields)+implementation+checks, text=True)
    subprocess.run([str(exe)],check=True)
print("PASS unique reward choice, valid token, duplicate response, both recipients and session cleanup")
