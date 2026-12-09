"""Verify the actual native ZIP writer and recovery using Python's independent ZIP reader."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

root=Path(sys.argv[1])/"Code"
with tempfile.TemporaryDirectory() as temp:
    tmp=Path(temp)
    source=tmp/"archive.cpp"
    source.write_text(r'''
#include <DiagnosticArchive.h>
#include <cassert>
#include <iostream>

using namespace RuntimeDiagnostics;
void Write(const fs::path& file,std::string_view text)
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file,std::ios::binary);
    out.write(text.data(),static_cast<std::streamsize>(text.size()));
}
int main(int argc,char** argv)
{
    assert(argc==2);
    const auto root=fs::path(argv[1])/"Diagnostics";
    const auto complete=root/"client-101"/"Report.tsv";
    const auto partial=root/"client-202"/"Report.tsv";
    const std::string header="seq\tunix_ms\tmono_ms\tstage\tevidence\n";
    const auto begin=[&](std::string role,unsigned id){
        return header+"0\t100\t1\tBEGIN\tschema=3;role="+role+";capture="+std::to_string(id)+
            ";build=test;source_revision=0123456789abcdef0123456789abcdef01234567\n";
    };
    Write(complete,begin("client",101)+"1\t101\t2\tuser_problem\tmanual note\n2\t102\t3\tEND\tlost=0;io_error=0\n");
    Write(partial,begin("client",202)+"1\t101\t2\tdrop_send\ttoken=7 sent=true\n2\t102");
    Write(root/"server-303"/"Report.tsv",begin("server",303)+"1\t101\t2\tEND\tlost=2;io_error=0\n");
    Write(root/"client-404"/"Report.tsv",begin("client",999));
    Write(root/"client-505"/"Report.tsv",begin("client",505));
    fs::resize_file(root/"client-505"/"Report.tsv",MaxLocalReport+1);
    auto old=fs::file_time_type::clock::now()-std::chrono::hours(2);
    fs::last_write_time(complete,old);
    fs::last_write_time(partial,old+std::chrono::hours(1));
    fs::last_write_time(root/"client-404"/"Report.tsv",old);
    fs::last_write_time(root/"client-505"/"Report.tsv",old);
    assert(SelectLocalReport(root,"client",0,0)==partial);
    assert(SelectLocalReport(root,"client",101,101).empty());
    assert(SelectLocalReport(root,"client",101,0)==complete);
    assert(SelectLocalReport(root,"client",9876,0).empty());
    assert(SelectLocalReport(root,"../client",0,0).empty());
    // A symlink pointing at a valid report is not an allowed source.
    fs::create_directories(root/"client-606");
    fs::create_symlink(complete,root/"client-606"/"Report.tsv");
    assert(SelectLocalReport(root,"client",606,0).empty());
    // Ties are explicitly ambiguous.
    fs::last_write_time(complete,fs::last_write_time(partial));
    assert(SelectLocalReport(root,"client",0,0).empty());
    fs::last_write_time(complete,old);
    for(const auto id:{404u,505u,606u,777u})
    {
        bool refused=false;
        try{(void)ExportLocalReport(root,"client",id,0);}catch(...){refused=true;}
        assert(refused);
    }
    const auto one=ExportLocalReport(root,"client",101,0);
    const auto two=ExportLocalReport(root,"client",0,0);
    const auto three=ExportLocalReport(root,"server",303,0);
    std::cout<<one.string()<<"\n"<<two.string()<<"\n"<<three.string()<<"\n";
    // Exercise asynchronous job and exact capture; no game world dependency.
    ExportJob job;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    assert(job.Start(root,"client",202));
    for(unsigned i=0;i<1000&&job.GetState()==ExportState::Working;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.GetState()==ExportState::Complete);
    assert(fs::is_regular_file(job.Path()));
    assert(job.Start(root,"client",777));
    for(unsigned i=0;i<1000&&job.GetState()==ExportState::Working;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.GetState()==ExportState::Failed&&job.Path().empty());
    assert(fs::is_regular_file(complete)&&fs::is_regular_file(partial));
}
''',encoding="utf-8")
    exe=tmp/"archive"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    "-I",str(root/"common"),str(source),"-lz","-o",str(exe)],check=True)
    outputs=subprocess.check_output([str(exe),temp],text=True).splitlines()
    assert len(outputs)==3
    for output,role,capture,complete,lost in zip(outputs,("client","client","server"),(101,202,303),(True,False,False),(0,None,2)):
        path=Path(output)
        assert path.name=="STM-Diagnostics.zip"
        entry="Server/Report.tsv" if role=="server" else "Client-A/Report.tsv"
        with zipfile.ZipFile(path) as archive:
            assert archive.testzip() is None
            assert set(archive.namelist())=={"Manifest.json","Results.json","MODEL-README.md",entry}
            actual=archive.read(entry)
            assert actual==(tmp/"Diagnostics"/f"{role}-{capture}"/"Report.tsv").read_bytes()
            manifest=json.loads(archive.read("Manifest.json"))
            source=manifest["sources"][0]
            assert manifest["scope"]=="local_only" and source["complete"]==complete and source["lost"]==lost
            assert source["capture"]==str(capture) and source["role"]==role
            assert source["source_revision"]=="0123456789abcdef0123456789abcdef01234567"
            result=json.loads(archive.read("Results.json"))
            assert result["analysis_pending"] and not result["findings"]
            assert result["status"]==("NOT_VERIFIED" if complete else "INCOMPLETE")
            assert str(tmp).encode() not in archive.read("Manifest.json")
    assert not list((tmp/"Diagnostics"/"Exports").rglob("Report.partial"))
print("PASS native ZIP CRC, manifest, exact/recovery selection, aborted/lost streams, limits, async export and refusal")
