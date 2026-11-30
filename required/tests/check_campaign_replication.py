"""Run the production campaign pull/receive logic and physical journal."""
from pathlib import Path
import sys, subprocess, tempfile
common=Path(sys.argv[1],"Code/common").resolve()
test=r"""
#include "CampaignReplication.h"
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
}
"""
with tempfile.TemporaryDirectory() as folder:
    src=Path(folder,"replication.cpp");src.write_text(test)
    exe=Path(folder,"test")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-Wno-unused-parameter","-I",str(common),str(common/"CampaignReplication.cpp"),str(common/"CampaignJournal.cpp"),str(common/"QuestJournalDisk.cpp"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe),folder],check=True)
print("PASS campaign replication, interruption, stale reply, corruption, wrong identity, divergence")
