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
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    assert(job.Start(root,"client",202,0,true,false,true));
    for(unsigned i=0;i<1000&&job.GetState()==ExportState::Working;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.GetState()==ExportState::Complete&&fs::is_regular_file(job.Path()));

    // Independently selected source buffers; use actual identity fields
    // and overlap, not wall-clock equality or directory ordering.
    const auto joined=root/"joined";
    const auto clientA=joined/"client-101"/"Report.tsv";
    const auto clientB=joined/"client-202"/"Report.tsv";
    const auto server=joined/"server-303"/"Report.tsv";
    const std::string joinA="player=10 client_capture=101 server_capture=303 party=8";
    const std::string joinB="player=20 client_capture=202 server_capture=303 party=8";
    const auto endRow=[](unsigned seq){return std::to_string(seq)+"\t200\t"+std::to_string(seq+1)+"\tEND\tlost=0;io_error=0\n";};
    Write(clientA,begin("client",101)+"1\t101\t2\tserver_link\tplayer=10 client_capture=101 server_capture=303\n"
        "2\t102\t3\tnamed_save_result\ttoken=11 accepted=true files_confirmed=true\n"
        "3\t103\t4\tuser_problem\tmanual observation\n"+endRow(4));
    Write(clientB,begin("client",202)+"1\t101\t2\tserver_link\tplayer=20 client_capture=202 server_capture=303\n"
        "2\t102\t3\tcontainer_native_snapshot\tapplied=false\n"+endRow(3));
    const auto serverText=begin("server",303)+"1\t101\t2\tparticipant_join\t"+joinA+
        "\n2\t102\t3\tparticipant_join\t"+joinB+"\n3\t103\t4\tparticipant_left\tplayer=10 client_capture=101\n"+endRow(4);
    Write(server,serverText);
    const auto a=LoadLocalReport(joined,"client",101),b=LoadLocalReport(joined,"client",202);
    const auto s=LoadLocalReport(joined,"server",303);
    assert(LinkedDuo(a,b,s));
    assert(!LinkedDuo(a,a,s));
    const auto local=ExportWithLocalServer(joined,101,0);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    const auto all=ExportLinkedDuo(joined,a,b,s);
    std::cout<<local.string()<<"\n"<<all.string()<<"\n";
    Write(server,begin("server",303)+"1\t101\t2\tparticipant_join\t"+joinA+
        "\n2\t102\t3\tparticipant_left\tplayer=10 client_capture=101\n3\t103\t4\tparticipant_join\t"+joinB+"\n"+endRow(4));
    assert(!LinkedDuo(a,b,LoadLocalReport(joined,"server",303)));
    Write(server,begin("server",303)+"1\t101\t2\tparticipant_join\t"+joinA+"\n"+endRow(2));
    assert(!LinkedDuo(a,b,LoadLocalReport(joined,"server",303)));
    assert(!LinkedServer(b,LoadLocalReport(joined,"server",303)));
    Write(server,serverText);
    auto changed=b;changed.Info.Revision="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    assert(!LinkedDuo(a,changed,s));
    Write(server,begin("server",303)+"1\t101\t2\tparticipant_join\t"+joinA+"\n");
    bool refused=false;
    try{(void)ExportWithLocalServer(joined,101,0);}catch(...){refused=true;}
    assert(refused);
    assert(fs::is_regular_file(clientA)&&fs::is_regular_file(clientB));

    const auto recovery=root/"recovery";
    const auto crashed=recovery/"server-801"/"Report.tsv";
    Write(crashed,begin("server",801)+"1\t101\t2\tparticipant_join\tplayer=10 client_capture=101 server_capture=801 party=8\n2\t102");
    fs::last_write_time(crashed,old);
    const auto newer=recovery/"server-802"/"Report.tsv";
    Write(newer,begin("server",802));
    const auto cutoff=fs::file_time_type::clock::now();
    fs::last_write_time(newer,cutoff+std::chrono::hours(1));
    const auto recovered=RecoverPreviousServer(recovery,cutoff);
    assert(!recovered.empty()&&fs::is_regular_file(recovered));
    assert(RecoverPreviousServer(recovery,cutoff).empty());
    assert(fs::is_regular_file(crashed)&&fs::is_regular_file(newer));
    const auto crashClient=recovery/"client-803"/"Report.tsv";
    Write(crashClient,begin("client",803)+
        "1\t101\t2\tcrash_evidence\tkind=exception_handler_entered\n"
        "2\t102\t3\tcrash_evidence\tkind=exception_observed code=c0000005 flags=0\n"
        "3\t103\t4\tnative\tVectoredExceptionHandler: coredump created -> flush logs.\n"
        "4\t104\t5\tnative\tVectoredExceptionHandler: exception code is c0000005, at address 0x1234, flags 0 \n"
        "5\t105\t6\tcrash_evidence\tkind=exception_observed code=bad/path flags=0\n");
    const auto crashZip=ExportLocalReport(recovery,"client",803,0);
    std::cout<<recovered.string()<<"\n"<<crashZip.string()<<"\n";

    // Run the real writer up to the actual ZIP/transfer limit. Pace batches
    // using the flushed file size so queue saturation alone cannot satisfy
    // this regression. The final over-limit rows must be counted as lost.
    const auto boundedRoot=root/"bounded";
    Session bounded;
    const auto boundedId=bounded.Start(boundedRoot,"client","test");
    assert(boundedId);
    for(unsigned i=0;i<1000&&bounded.GetState()==State::Starting;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(bounded.GetState()==State::Recording);
    const auto boundedPath=bounded.Path();
    const std::string payload(4096,'x');
    uint64_t attempted=0;
    constexpr unsigned batch=128;
    const auto record=[&](unsigned n){
        for(unsigned i=0;i<n;++i){bounded.Record("size_event",payload);++attempted;}
    };
    auto bytes=fs::file_size(boundedPath);
    while(bytes+batch*(payload.size()+128)<MaxLocalReport-512)
    {
        const auto expected=bytes+batch*payload.size();
        record(batch);
        for(unsigned i=0;i<1000&&fs::file_size(boundedPath)<expected;++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        bytes=fs::file_size(boundedPath);
        assert(bytes>=expected);
    }
    record(512);
    bounded.Stop();bounded.Wait();
    assert(bounded.GetState()==State::Incomplete);
    bytes=fs::file_size(boundedPath);
    assert(bytes<=MaxLocalReport&&bytes>MaxLocalReport-8192);
    const auto limited=LoadLocalReport(boundedRoot,"client",boundedId);
    assert(limited.Info.Ended&&!limited.Info.Complete&&limited.Info.IoError=="0");
    assert(limited.Bytes.ends_with(";io_error=0;size_limit=1\n"));
    uint64_t recorded=0;
    EachReportRow(limited.Bytes,[&](const auto& parts,uint64_t){
        if(parts[3]=="size_event")++recorded;
    });
    assert(attempted>recorded&&ParseCapture(limited.Info.Loss)==attempted-recorded);
    const auto limitedZip=ExportLocalReport(boundedRoot,"client",boundedId,0);
    assert(fs::is_regular_file(limitedZip));
    std::cout<<limitedZip.string()<<"\n";
}
''',encoding="utf-8")
    exe=tmp/"archive"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    "-I",str(root/"common"),str(source),"-lz","-o",str(exe)],check=True)
    outputs=subprocess.check_output([str(exe),temp],text=True).splitlines()
    assert len(outputs)==8
    for output,role,capture,complete,lost in zip(outputs,("client","client","server"),(101,202,303),(True,False,False),(0,None,2)):
        path=Path(output)
        assert path.name=="STM-Diagnostics.zip"
        entry="Server/Report.tsv" if role=="server" else "Client-A/Report.tsv"
        with zipfile.ZipFile(path) as archive:
            assert archive.testzip() is None
            assert set(archive.namelist())=={"Manifest.json","Results.json","CrashEvidence.json","MODEL-README.md",entry}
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
    for output,scope,missing in zip(outputs[3:5],("local_client_server","linked_duo"),(["Client-B"],[])):
        with zipfile.ZipFile(output) as archive:
            assert archive.testzip() is None
            manifest=json.loads(archive.read("Manifest.json"))
            assert manifest["scope"]==scope and manifest["missing_sources"]==missing
            assert "Client-A/Report.tsv" in archive.namelist() and "Server/Report.tsv" in archive.namelist()
            assert ("Client-B/Report.tsv" in archive.namelist())==(scope=="linked_duo")
            result=json.loads(archive.read("Results.json"))
            summaries=result["native_summaries"]
            obs=summaries[0]["observations"]
            assert [(item["code"],item["status"]) for item in obs]==[
                ("named_save_result","PASS_OBSERVED"),("user_problem","USER_REPORTED_FAIL")]
            assert obs[0]["seq"]==2 and obs[0]["line"]==4
            if scope=="linked_duo":
                assert summaries[1]["observations"][0]["status"]=="FAIL_OBSERVED"
            assert result["analysis_pending"]
    with zipfile.ZipFile(outputs[5]) as archive:
        src=json.loads(archive.read("Manifest.json"))["sources"][0]
        assert src["capture"]=="801" and not src["complete"] and not src["end_observed"]
        crash=json.loads(archive.read("CrashEvidence.json"))["sources"][0]
        assert not crash["end_observed"] and not crash["observations"]
    with zipfile.ZipFile(outputs[6]) as archive:
        data=archive.read("CrashEvidence.json")
        crash=json.loads(data)["sources"][0]
        assert not crash["end_observed"]
        assert [x["seq"] for x in crash["observations"]]==[1,2,3,4]
        assert b"0x1234" not in data and b"bad/path" not in data
        assert crash["observations"][1]["evidence"]=="kind=exception_observed code=c0000005 flags=0"
    with zipfile.ZipFile(outputs[7]) as archive:
        assert archive.testzip() is None
        manifest=json.loads(archive.read("Manifest.json"))
        source=manifest["sources"][0]
        assert source["end_observed"] and not source["complete"] and source["lost"]>0
        assert archive.getinfo("Client-A/Report.tsv").file_size<=64*1024*1024
        assert archive.read("Client-A/Report.tsv").endswith(b";io_error=0;size_limit=1\n")
    assert not list((tmp/"Diagnostics"/"Exports").rglob("Report.partial"))
print("PASS native ZIP CRC, manifest, exact/recovery selection, aborted/lost streams, limits, async export and refusal")
