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
# Static routing regression: the old stream must not run in a ready or
# failed campaign. This checks source guards, not native runtime behavior.
client = (common.parent/"client/Services/Generic/QuestJournal.cpp").read_text(encoding="utf-8")
server = (common.parent/"server/Services/QuestJournal.cpp").read_text(encoding="utf-8")
guard = "campaignLink.State()!=CampaignReplication::Link::Mode::Disabled"
for source, name in [(client, "PollJournal"), (client, "OnJournalRecord"),
                     (server, "RecordQuest"), (server, "OnJournalRequest")]:
    body = source.split("void QuestService::"+name+"(", 1)[1].split("{", 1)[1]
    assert guard in body[:450], name
# Legacy storage must use the same initialized physical root as campaigns,
# not the reverse-routed executable name or working directory under MO2.
legacy = server.split("std::filesystem::path LegacyJournalRoot()", 1)[1].split("\n}", 1)[0]
assert 'if (campaignRoot.empty()) return {};' in legacy
assert 'return campaignRoot.parent_path()/"config"/"CoopJournal";' in legacy
assert 'GetPath()' not in legacy and 'current_path()' not in legacy
assert 'const auto kJournal=LegacyJournalRoot();' in server
assert 'if (!kJournal.is_absolute()) return;' in server
assert 'campaignRoot=root;' in server
print("PASS durable records, retries, competing writers, partial file, gap, independent host and guest cursors; legacy routing guards")

