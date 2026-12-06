"""Check the production journal publication and restart behavior on a real filesystem."""
import subprocess
import sys
import tempfile
from pathlib import Path

common = Path(sys.argv[1], "Code/common").resolve()
test = r"""
#include "QuestJournalDisk.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
using namespace QuestJournalDisk;
int main(int argc, char** argv){
    std::filesystem::path host=std::filesystem::path(argv[1])/"host", guest=std::filesystem::path(argv[1])/"guest";
    auto stream=CreateStream(host);assert(stream && CreateStream(host)!=stream);
    auto dir=host/std::to_string(stream);
    std::ofstream(dir/"1.tsv.aborted.tmp")<<"partial";
    assert(Contiguous(host,stream)==0);
    assert(Store(host,stream,2,"quest-v1\tSkyrim.esm\t01\tstage\t20"));
    assert(Contiguous(host,stream)==0);
    assert(Store(host,stream,1,"first"));
    assert(Store(host,stream,1,"first")&&!Store(host,stream,1,"conflicting"));
    assert(Contiguous(host,stream)==2);
    std::thread a([&]{assert(Store(host,stream,3,"same"));});
    std::thread b([&]{assert(Store(host,stream,3,"same"));});a.join();b.join();
    assert(!Store(host,stream,4,"bad\nrow") && !Store(host,stream,0,"zero"));
    assert(Store(guest,stream,1,"first"));
    assert(Contiguous(guest,stream)==1);
    assert(Store(guest,stream,2,"quest-v1\tSkyrim.esm\t01\tstage\t20") && Store(guest,stream,3,"same"));
    assert(Contiguous(guest,stream)==3 && Contiguous(host,stream)==3);
    std::ifstream file(guest/std::to_string(stream)/"1.tsv");std::string row;std::getline(file,row);assert(row=="1\tfirst");
}
"""
with tempfile.TemporaryDirectory() as folder:
    src = Path(folder, "journal_test.cpp")
    src.write_text(test)
    binary = Path(folder, "journal_test")
    subprocess.run(["g++", "-std=c++20", "-pthread", "-I", common, common/"QuestJournalDisk.cpp", src, "-o", binary], check=True)
    subprocess.run([binary, folder], check=True)
# The obsolete parallel stream must not return to the runtime.
client = (common.parent/"client/Services/Generic/QuestJournal.cpp").read_text(encoding="utf-8")
server = (common.parent/"server/Services/QuestJournal.cpp").read_text(encoding="utf-8")
assert "void QuestService::PollJournal(" not in client
assert "void QuestService::OnJournalRequest(" not in server
assert "CampaignReplication::Serve(" in server
assert "campaignRoot=root;" in server
# The real quest handler must not make accepted ordinary progress wait
# for a signing key or a flush. Protected/physical paths retain their guards.
quest = (common.parent/"server/Services/QuestService.cpp").read_text(encoding="utf-8")
publication = quest[quest.index("const bool eligible=durable&&!bind"):quest.index("// The sender stores evidence/ticket; it never replays its own action.")]
assert "const bool deferred=eligible;" in publication
assert "if(deferred&&!recoveryPrior.empty())" in publication
assert "eligible&&!hasBarrier?CampaignAccess::RecoveryPrefix()" in publication
assert "FlushPending()" not in publication
assert "StoreQuestRun(authority.Journal, key, character, next" in publication
assert "if(durable&&(hasBarrier||message.PhysicalStage||message.UnconfirmedStage)&&!directTail) return;" in publication
assert "(!hasBarrier||directTail)" in publication
assert "QuestPhysicalStage::DirectTail(*physical,scopedKey,next.Generation," in quest
assert "QuestPhysicalStage::DirectTail(*physical,liveScope,run.Generation," in quest
assert "outgoing.ExpectedInstance=*instance;" in quest
assert "RestoreQuestRun(authority.Journal,formKey,run,targets)" in quest
# Refuse to skip a missing prefix, but retain the accepted live run when
# storage is the cause. Invalid/conflicting events cannot take this route.
assert "if (eligible && storageResult==CampaignJournal::Result::StorageError)" in publication
assert "authority.Fail();" in publication and "run=std::move(next);" in publication
assert "NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory" in publication
assert "reply.State=CampaignReplication::Status::LiveOnly;" in server
assert "reply.State==CampaignReplication::Status::LiveOnly" in client
assert "STM server history suspended; live session continues" in client
print("PASS durable rows, retries, competing writers, gaps, automatic campaign routing and nonblocking witness publication")

# Verify the actual direct action path precedes the replication/admission
# branch and is not polled or interpreted as a journal row.
reserve=quest[quest.index("bool CampaignAccess::ReserveQuestPickup("):quest.index("static void OpenLiveRewardStage(")]
assert "FlushPending()" not in reserve
assert "liveQuestOriginals.Reserve(" in reserve
assert "liveQuestOriginals.Hold(" in reserve
assert server.index("if (!p.PickupClaim.empty())")<server.index("const bool admitted=CampaignAccess::Admit(")
assert "Status::PickupDecision" in server
poll=client[client.index("void QuestService::PollCampaign("):client.index("void QuestService::OnCampaignRecord(")]
assert "request.PickupClaim" not in poll
assert "SendLiveQuestClaim(world,deferredQuestPickup->Claim.Encode()" in client
assert 'SendLiveQuestClaim(world,"turnin "+deferredQuestTurnIn->Claim.Encode()' in client
receive=client[client.index("void QuestService::OnCampaignRecord("):]
assert receive.index("Status::PickupDecision")<receive.index("campaignLink.State()!=CampaignReplication::Link::Mode::Ready")
assert "FindNativeTurnIn(" in client and "FindSpentQuestStack(*player,base,evidence.QuestId,evidence.QuestRef,evidence.QuestAlias)" in client
assert "pending.Epoch!=dragonLoadEpoch.load" in client and "pickup.Epoch!=dragonLoadEpoch.load" in client
print("PASS direct native pickup and physical-holder turn-in separate from history replication")
