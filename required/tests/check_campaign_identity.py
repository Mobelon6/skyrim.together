"""Test the real save stamp codec and server admission with the generated ESP."""
import struct, subprocess, sys, tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/"required/tools"))
from build_trade_plugin import make
data=make()
kind,length,flags,form,*_=struct.unpack_from("<4sIIIIHH",data)
assert kind==b"TES4" and flags==0x200 and form==0
end=24+length
assert struct.unpack_from("<I",data,38)[0]>=0x810
assert data[end:end+4]==b"GRUP" and data[end+8:end+12]==b"GLOB"
globals_end=end+struct.unpack_from("<I",data,end+4)[0]
assert end+24<=globals_end<=len(data)
i=end+24
names=[]
while i<globals_end:
    kind,length,flags,form,*_=struct.unpack_from("<4sIIIIHH",data,i)
    assert kind==b"GLOB" and flags==0 and form==(0x01000800+len(names) if len(names)<16 else 0x01000813+len(names)-16)
    start=i+24;stop=start+length
    fields={}
    while start<stop:
        tag,size=struct.unpack_from("<4sH",data,start);start+=6
        fields[tag]=data[start:start+size];start+=size
    assert start==stop and fields[b"FNAM"]==b"f" and fields[b"FLTV"]==bytes(4)
    names.append(fields[b"EDID"].rstrip(b"\0").decode())
    i=stop
assert i==globals_end
assert names==["STRTradeStreamLow","STRTradeStreamMiddle","STRTradeStreamHigh","STRTradeCursor","STRCampaignCampaignLow","STRCampaignCampaignMiddle","STRCampaignCampaignHigh","STRCampaignCharacterLow","STRCampaignCharacterMiddle","STRCampaignCharacterHigh","STRCampaignRevisionLow","STRCampaignRevisionHigh","STRCampaignTagLow","STRCampaignTagMiddle","STRCampaignTagHigh","STRCampaignSchema"]+[f"STRDragonSoulReceipt{i:02d}" for i in range(32)]+["STRUniqueAzuraReward","STRUniqueBlackStarReward","STRConstructionMaterialCursor"]
common=Path(sys.argv[1],"Code/common").resolve()
test=r"""
#include "CampaignIdentity.h"
#include "CampaignFollower.h"
#include <cassert>
#include <fstream>
#include <limits>
using namespace CampaignIdentity;
using namespace CampaignJournal;
namespace fs=std::filesystem;
int main(int argc,char** argv)
{
    const fs::path root=argv[1];
    Journal journal;
    assert(journal.Open(root/"authority",71,"profile",true));
    const auto zero=journal.Current();
    Stamp a{71,UINT64_MAX,zero},out;
    Fields blank{};
    assert(Decode(blank,out)==SaveState::Empty);
    auto fields=Encode(a);
    assert(fields && Decode(*fields,out)==SaveState::Valid && out==a);
    assert(Known(journal,71,out));
    assert(!Known(journal,72,out));
    auto extreme=Stamp{UINT64_MAX,UINT64_MAX,{UINT32_MAX-1,UINT64_MAX}};
    assert(Decode(*Encode(extreme),out)==SaveState::Valid && out==extreme);
    assert(!Encode({71,0,zero}));
    auto bad=*fields;bad[11]=0;assert(Decode(bad,out)==SaveState::Invalid);
    bad=*fields;bad[2]=1048576;assert(Decode(bad,out)==SaveState::Invalid);
    bad=*fields;bad[6]=0.25f;assert(Decode(bad,out)==SaveState::Invalid);
    bad=*fields;bad[8]=std::numeric_limits<float>::quiet_NaN();assert(Decode(bad,out)==SaveState::Invalid);
    assert(journal.Append(zero,{"one","test","value"})==Result::Committed);
    // A save on a valid older revision is recognizable; it is not automatically advanced.
    assert(Known(journal,71,a));
    a.Applied.Tag++;assert(!Known(journal,71,a));
    a.Applied={7,zero.Tag};assert(!Known(journal,71,a));
    TradeProperties::FormKey npc{"skyrim.esm",81},second{"example.esp",81};
    auto owners=CampaignFollower::Read(journal);assert(owners&&owners->empty());
    assert(CampaignFollower::Write(journal,*owners,npc,42,true));
    auto hired=journal.Current();
    assert(CampaignFollower::Write(journal,*owners,npc,42,true)&&journal.Current()==hired);
    assert(!CampaignFollower::Write(journal,*owners,second,42,true));
    assert(!CampaignFollower::Write(journal,*owners,npc,7,true));
    assert(!CampaignFollower::Write(journal,*owners,npc,7,false));
    Journal restarted;assert(restarted.Open(root/"authority",71,"profile",false));
    auto restored=CampaignFollower::Read(restarted);
    assert(restored&&*restored==*owners);
    assert(CampaignFollower::Write(restarted,*restored,npc,42,false));
    assert(!CampaignFollower::Write(restarted,*restored,npc,42,true)); // stale native alias from an older ESS
    assert(CampaignFollower::Write(restarted,*restored,npc,7,true,true));
    assert(CampaignFollower::Write(restarted,*restored,second,42,true));
    assert(CampaignFollower::Read(restarted)==restored);
    const std::string key1(64,'a'),key2(64,'b');
    {std::ofstream f(root/"Participants.txt");f<<"1 "<<key1<<"\n2 "<<key2<<"\n";}
    {std::ofstream f(root/"CharacterLink.txt");f<<"1 "<<key1<<"\n";}
    auto credential=ReadCredential(root);assert(credential && credential->Character==1);
    Admission admission;assert(admission.Load(root));
    assert(!admission.Claim(1,{1,key2}));
    assert(admission.Claim(1,*credential));
    assert(admission.Claim(1,*credential));
    assert(!admission.Claim(2,*credential));
    assert(!admission.Claim(1,{2,key2}));
    assert(admission.Claim(2,{2,key2}));
    admission.Release(1);assert(admission.Claim(3,*credential));
    {std::ofstream f(root/"Participants.txt");f<<"1 "<<key1<<"\n2 "<<key1<<"\n";}
    assert(!admission.Load(root)&&!admission.Claim(1,*credential));
    {std::ofstream f(root/"CharacterLink.txt");f<<"1 "<<key1<<" unexpected\n";}
    assert(!ReadCredential(root));
    // Automatic private installation credentials: never regenerate a corrupt one.
    const auto host=root/"host"/"Campaigns",guest=root/"guest"/"Campaigns";
    const auto hs=InstallationSecret(host),gs=InstallationSecret(guest);
    assert(hs&&gs&&*hs!=*gs&&InstallationSecret(host)==hs&&InstallationSecret(guest)==gs);
    Admission first;
    assert(first.LoadAutomatic(host,100,true));
    const auto h=first.RegisterAutomatic(host,100,*hs),g=first.RegisterAutomatic(host,100,*gs);
    assert(h&&g&&*h!=*g&&first.RegisterAutomatic(host,100,*hs)==h);
    assert(!first.RegisterAutomatic(host,100,key1));
    assert(first.Claim(1,{*h,*hs})&&first.Claim(2,{*g,*gs}));
    assert(!first.Claim(3,{*h,*hs}));
    Admission reopened;
    assert(reopened.LoadAutomatic(host,100,false));
    assert(reopened.FindSecret(*hs)==h&&reopened.FindSecret(*gs)==g);
    assert(!reopened.Claim(1,{*h,*gs})&&reopened.Claim(1,{*h,*hs}));
    assert(!reopened.LoadAutomatic(host,200,false));
    assert(reopened.LoadAutomatic(host,200,true));
    assert(reopened.RegisterAutomatic(host,200,*hs)&&!reopened.FindSecret(*gs));
    {std::ofstream f(host/"identity"/"1"/"1.tsv",std::ios::trunc);f<<"corrupt";}
    assert(!InstallationSecret(host));
}
"""
with tempfile.TemporaryDirectory() as folder:
    src=Path(folder,"identity.cpp");src.write_text(test)
    exe=Path(folder,"test")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-Wno-unused-parameter","-I",str(common),str(common/"CampaignIdentity.cpp"),str(common/"CampaignJournal.cpp"),str(common/"QuestJournalDisk.cpp"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe),folder],check=True)
print("PASS stable ESP globals, save identity and revision codec, invalid stamps, participant admission and reconnect")
