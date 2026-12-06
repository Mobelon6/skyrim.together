"""Run the production campaign pull/receive logic and physical journal."""
from pathlib import Path
import sys, subprocess, tempfile
common=Path(sys.argv[1],"Code/common").resolve()
test=r"""
#include "CampaignReplication.h"
#include "QuestRecoveryWitness.h"
#include "QuestJournalDisk.h"
#include <cassert>
#include <filesystem>
#include <string>
#include <fstream>
#include <chrono>
#include <thread>
using namespace CampaignReplication;
using CampaignJournal::Result;
namespace fs=std::filesystem;
int main(int argc,char** argv)
{
    CampaignJournal::Journal h,g,other;
    const fs::path root=argv[1];
    assert(h.Open(root/"authority",71,"profile",true));
    assert(g.Open(root/"replica",71,"profile",true));
    assert(h.Append(h.Current(),{"one","quest","stage"})==Result::Committed);
    assert(h.Append(h.Current(),{"two","trade","item"})==Result::Committed);
    Pull p{71,1,"profile",g.Current()};
    auto r=Serve(h,71,"profile",p);
    assert(r.State==Status::Record&&r.Total==2&&r.Target.Revision==1);
    auto bad=r;bad.Nonce++;
    assert(Receive(g,p,bad)==Result::Conflict&&g.Current()==p.Base);
    bad=r;bad.Target.Tag++;
    assert(Receive(g,p,bad)==Result::Conflict&&g.Current()==p.Base);
    bad=r;bad.Row.back()='x';assert(Receive(g,p,bad)==Result::Conflict);
    assert(Receive(g,p,r)==Result::Committed);
    assert(Receive(g,p,r)==Result::Conflict);
    p.Nonce++;p.Base=g.Current();
    auto r2=Serve(h,71,"profile",p);
    assert(g.Open(root/"replica",71,"profile",false));
    assert(Receive(g,p,r2)==Result::Committed&&g.Current()==h.Current());
    p.Nonce++;p.Base=g.Current();
    r=Serve(h,71,"profile",p);
    assert(r.State==Status::Current&&Receive(g,p,r)==Result::Duplicate);
    auto stopped=r;stopped.State=Status::LiveOnly;
    assert(Receive(g,p,stopped)==Result::StorageError&&g.Current()==p.Base);
    stopped.Nonce++;assert(Receive(g,p,stopped)==Result::Conflict);
    auto decision=r;decision.State=Status::PickupDecision;
    assert(Receive(g,p,decision)==Result::Invalid&&g.Current()==p.Base);
    p.Base.Tag++;assert(Serve(h,71,"profile",p).State==Status::Conflict);
    p.Base=g.Current();p.Profile="wrong";assert(Serve(h,71,"profile",p).State==Status::Unavailable);
    p.Profile="profile";p.Campaign=72;assert(Serve(h,71,"profile",p).State==Status::Unavailable);
    p.Campaign=71;p.Nonce=0;assert(Serve(h,71,"profile",p).State==Status::Unavailable);
    assert(other.Open(root/"other",71,"profile",true));
    assert(other.Append(other.Current(),{"different","trade","branch"})==Result::Committed);
    p.Nonce=7;p.Base=other.Current();r=Serve(h,71,"profile",p);
    assert(r.State==Status::Conflict&&r.Row.empty());
    // Block the first row on disk, without blocking acceptance of ordinary
    // progress. No replica or strict transaction can skip the missing prefix.
    CampaignJournal::Journal live,mirror;
    assert(live.Open(root/"live",99,"profile",true));
    assert(mirror.Open(root/"mirror",99,"profile",true));
    const auto genesis=live.Current();
    const auto blocked=root/"live"/"99"/"2.tsv";
    std::ofstream(blocked)<<"conflict";
    assert(live.AppendDeferred(genesis,{"stage1","quest-progress-v1","stage 10"})==Result::Accepted);
    assert(live.AppendDeferred(live.Current(),{"stage2","quest-progress-v1","stage 20"})==Result::Accepted);
    assert(live.Current().Revision==2&&live.DurableCurrent()==genesis);
    assert(!live.At(1)&&!live.Export(1));
    assert(live.AppendDeferred(live.Current(),{"item","trade","item"})==Result::Invalid);
    assert(!live.FlushPending()&&live.PendingStorageError());
    assert(live.Append(live.Current(),{"trade","trade","protected"})==Result::StorageError);
    Pull pending{99,1,"profile",genesis};
    auto pendingReply=Serve(live,99,"profile",pending);
    assert(pendingReply.State==Status::Current&&pendingReply.Total==0);
    fs::remove(blocked);
    for(int i=0;i<80&&live.DurableCurrent().Revision!=2;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    assert(live.FlushPending()&&live.DurableCurrent()==live.Current());
    assert(live.Append(live.Current(),{"trade","trade","protected"})==Result::Committed);
    assert(live.DurableCurrent().Revision==3);
    for(unsigned i=1;i<=3;++i)
    {
        pending.Nonce++;pending.Base=mirror.Current();
        auto reply=Serve(live,99,"profile",pending);
        assert(reply.Target.Revision==i&&Receive(mirror,pending,reply)==Result::Committed);
    }
    CampaignJournal::Journal reopened;
    assert(reopened.Open(root/"live",99,"profile",false)&&reopened.Current()==live.Current());
    // The host and guest retain an identical opaque witness. If the
    // authority loses the row before writing, either copy may supply it.
    // The test uses an identity digest to exercise exact history framing;
    // production verifies a server HMAC before entering Classify.
    namespace W=QuestRecoveryWitness;
    const auto digest=[](std::string s){return s;};
    const std::string initial(64,'a');
    CampaignJournal::Journal recovered;
    assert(recovered.Open(root/"recovered",123,"profile",true));
    W::Receipt witness{123,1,initial,std::string(64,'b'),"quest 1 0 10 8 101"};
    const auto encoded=witness.Encode();
    auto decoded=W::Decode(encoded);assert(decoded&&decoded->Body()==witness.Body());
    assert(!W::Decode(encoded+"\n"));
    assert(QuestJournalDisk::Store(root/"host-witness",witness.Stream(),1,encoded));
    assert(QuestJournalDisk::Store(root/"guest-witness",witness.Stream(),1,encoded));
    fs::remove_all(root/"host-witness");
    std::string fromGuest;
    assert(QuestJournalDisk::Read(root/"guest-witness",witness.Stream(),1,fromGuest));
    decoded=W::Decode(fromGuest);assert(decoded&&decoded->Campaign==123);
    // Reconnect may have recorded a personal save checkpoint first.
    const CampaignJournal::Operation checkpoint{"checkpoint","save-checkpoint-v1","save"};
    assert(recovered.Append(recovered.Current(),checkpoint)==Result::Committed);
    assert(W::Advance(initial,checkpoint,digest)==initial);
    const CampaignJournal::Operation door{"estate-door-2","estate-door-v1","12268 68656172746866697265732e65736d.100 6"};
    assert(recovered.AppendDeferred(recovered.Current(),door)==Result::Accepted);
    assert(W::Advance(initial,door,digest)==initial);
    assert(W::Classify(recovered,*decoded,initial)==W::Decision::Append);
    assert(recovered.AppendDeferred(recovered.Current(),{"quest-progress-2","quest-progress-v1",decoded->Payload})==Result::Accepted);
    auto next=W::Advance(initial,recovered.Operations().back(),digest);
    assert(next!=initial);
    assert(W::Classify(recovered,*decoded,next)==W::Decision::AlreadyRecorded);
    auto conflict=*decoded;conflict.Payload="quest 1 0 20 8 202";
    assert(W::Classify(recovered,conflict,next)==W::Decision::Conflict);
    assert(recovered.FlushPending());
    CampaignJournal::Journal recoveredRestart;
    assert(recoveredRestart.Open(root/"recovered",123,"profile",false));
    assert(W::Recorded(recoveredRestart,*decoded)&&recoveredRestart.Operations().size()==3);
    // Separate automatic campaigns under the installation's Campaigns directory.
    Link a,b,c;
    const auto base=root/"Campaigns";
    assert(a.OpenAutomatic(base,true,101,true)&&a.Automatic()&&a.Root==base/"101");
    assert(b.OpenAutomatic(base,false,101,true)&&b.Journal.Current()==a.Journal.Current());
    assert(a.Journal.Append(a.Journal.Current(),{"automatic","quest","stage"})==Result::Committed);
    Pull req{101,10,a.Profile,b.Journal.Current()};
    assert(Receive(b.Journal,req,Serve(a.Journal,101,a.Profile,req))==Result::Committed);
    assert(c.OpenAutomatic(base,true,101,false)&&c.Journal.Current()==a.Journal.Current());
    assert(!c.OpenAutomatic(base,true,101,true)&&c.Campaign==101);
    assert(c.OpenAutomatic(base,true,102,true)&&c.Journal.Current().Revision==0);
    assert(a.Journal.Current().Revision==1&&fs::is_directory(base/"101")&&fs::is_directory(base/"102"));
    assert(!c.OpenAutomatic(base,true,103,false)&&c.Campaign==102);
    // Retired operations still belong to the hash chain of an existing campaign.
    for (const auto* kind:{"quest-word-v1","dragon-death-v1","quest-sleep-move-v1"})
    {
        const auto initial=a.Journal.Current();
        assert(a.Journal.Append(initial,{kind,kind,"historical"})==Result::Committed);
        Pull next{101,initial.Revision+20,a.Profile,initial};
        assert(Receive(b.Journal,next,Serve(a.Journal,101,a.Profile,next))==Result::Committed);
    }
    Link reopenedAuto;
    assert(reopenedAuto.OpenAutomatic(base,false,101,false));
    assert(reopenedAuto.Journal.Current()==a.Journal.Current());
    assert(reopenedAuto.Journal.Operations().size()==4);
    // Failing recovery retains the verified disk prefix and identity.
    const auto saved=reopenedAuto.Journal.Current();
    reopenedAuto.Fail();
    assert(reopenedAuto.State()==Link::Mode::Failed&&reopenedAuto.Automatic());
    assert(reopenedAuto.Journal.Current()==saved&&reopenedAuto.Campaign==101);
    Link liveOnly;assert(liveOnly.OpenLiveOnly(101));
    assert(liveOnly.State()==Link::Mode::Failed&&!liveOnly.Journal.Ready());
    assert(!liveOnly.OpenLiveOnly(102)&&liveOnly.Campaign==101);

}
"""
with tempfile.TemporaryDirectory() as folder:
    src=Path(folder,"replication.cpp");src.write_text(test)
    exe=Path(folder,"test")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-Wno-unused-parameter","-I",str(common),str(common/"CampaignReplication.cpp"),str(common/"CampaignJournal.cpp"),str(common/"QuestJournalDisk.cpp"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe),folder],check=True)
print("PASS campaign replication, interruption, stale reply, corruption, wrong identity, divergence")
