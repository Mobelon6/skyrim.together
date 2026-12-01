"""Check conservative multi-client evidence matching and archive output."""
import importlib.util
from pathlib import Path
import tempfile, subprocess, sys, zipfile, json
tool=Path(__file__).resolve().parents[1]/"tools/analyze_runtime_diagnostics.py"
sys.path.insert(0,str(tool.parent))
spec=importlib.util.spec_from_file_location("diag",tool)
diag=importlib.util.module_from_spec(spec);spec.loader.exec_module(diag)
def report(lines,complete=True,build="build=x"):
    return {"build":build,"complete":complete,"events":lines,"plugins":["MATCH"]}
origin="STM drop observed: handle FF, base AB, count 2, debit 2, token 123"
sent="STM drop relay: token 123, count -2, drop true, sent true"
authority="STM drop relay: token 123, applied count -2, projected drop true, relayed true"
receiver="STM drop check: token 123, expected 2, observed 2, status MATCH"
pickup="STM pickup check: token 123, native inventory credit 2, tracked remaining 0"
claim="STM pickup authority: token 123, accepted 2, remaining 0"
retire="STM pickup retire: token 123, expected 0, status REF_ABSENT"
a=report([origin,sent,retire]);b=report([receiver,pickup])
r=diag.analyze(a,b,[authority,claim])["results"][0]
assert r["drop"]==r["pickup"]=="PASS_OBSERVED"
assert diag.analyze(b,a,[authority,claim])["results"][0]["origin"]=="guest"
assert diag.analyze(report([origin,sent]),report([]),[authority])["results"][0]["drop"]=="NOT_VERIFIED"
assert diag.analyze(report([origin,sent],False),b,[authority,claim])["results"][0]["drop"]=="NOT_VERIFIED"
assert diag.analyze(a,report(b["events"],build="build=y"),[authority])["results"][0]["drop"]=="NOT_VERIFIED"
assert diag.analyze(report([origin.replace("debit 2","debit 0"),sent]),b,[authority])["results"][0]["drop"]=="NOT_VERIFIED"
assert diag.analyze(a,report([receiver.replace("MATCH","WRONG_COUNT")]),[authority])["results"][0]["drop"]=="FAIL"
assert diag.analyze(a,b,[authority.replace("projected drop true","projected drop false")])["results"][0]["drop"]=="FAIL"
assert diag.analyze(a,b,[authority,claim,claim])["results"][0]["pickup"]=="NOT_VERIFIED"
# Failures must be localized even when no receiver event follows.
failed=diag.analyze(report([origin,sent.replace("sent true","sent false")]),report([]),[])
assert failed["results"][0]["drop"]=="FAIL"
assert any(f["code"]=="DROP_SEND_FAILED" and f["certainty"]=="CONFIRMED_FAILURE" for f in failed["findings"])
gate="STM drop authority blocked: token 123, reason stale ownership epoch, entity 5, epoch 2, drop true, count -2"
blocked=diag.analyze(report([origin,sent]),report([]),[gate])
assert blocked["results"][0]["drop"]=="FAIL"
finding=next(f for f in blocked["findings"] if f["code"]=="DROP_AUTHORITY_BLOCKED")
assert finding["actual"]["reason"]=="stale ownership epoch" and finding["evidence"][0]["line"]==1
assert finding["source"]["path"].endswith("server/Services/InventoryService.cpp")
assert diag.analyze(report([origin,sent]),report([]),[gate.replace("drop true","drop false")])["results"][0]["drop"]=="NOT_VERIFIED"
refusal="STM native ContainerMenu open refused: scratch chest inventory cannot be cleared (session 7, shared target 0)"
trade=diag.analyze(report([refusal]),report([]),[])
assert trade["findings"][0]["actual"]["reason"]=="scratch chest inventory cannot be cleared"
assert trade["findings"][0]["certainty"]=="CONFIRMED_GATE"
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    def write(path,data):
        rows=["unix_ms\tstage\tevidence","1\tBEGIN\tbuild=x"]
        rows += ["2\tnative\t"+e for e in data["events"]]
        rows+=["3\tEND\tlost=0;io_error=0"]
        path.write_text("\n".join(rows)+"\n",encoding="utf-8")
    write(root/"host.tsv",a);write(root/"guest.tsv",b)
    (root/"server.log").write_text("password=secret\n"+authority+"\n"+claim,encoding="utf-8")
    out=root/"report.zip"
    subprocess.run([sys.executable,str(tool),str(root/"host.tsv"),str(root/"guest.tsv"),str(root/"server.log"),str(out)],check=True,capture_output=True)
    with zipfile.ZipFile(out) as z:
        assert set(z.namelist())=={"Results.json","Host.tsv","Guest.tsv","Server-events.log","MODEL-README.md"}
        assert json.loads(z.read("Results.json"))["results"][0]["pickup"]=="PASS_OBSERVED"
        assert b"secret" not in z.read("Server-events.log")
    truncated=root/"truncated.tsv"
    truncated.write_text("unix_ms\tstage\tevidence\n1\tBEGIN\tbuild=x\n2\tscenario_begin\tTRADE-01\n3\tnative\t"+refusal+"\n4\tnat",encoding="utf-8")
    parsed=diag.read_client(truncated)
    assert not parsed["complete"] and parsed["malformed_lines"]==[5]
    assert parsed["native_rows"][0]["scenario"]=="TRADE-01" and parsed["native_rows"][0]["line"]==4
    finding=diag.analyze(parsed,report([]),[])["findings"][0]
    assert finding["evidence"][0]["line"]==4 and finding["active_scenario"]=="TRADE-01"
    manual=root/"manual.tsv"
    manual.write_text("unix_ms\tstage\tevidence\n1\tBEGIN\tbuild=x\n2\tscenario_plan\tHOME-01\n3\tscenario_expectation\tHOME-01 gold debit once\n4\tscenario_begin\tHOME-01\n5\tnative\tSTM city house A2: expected debit 0, observed 500\n6\tscenario_result\tHOME-01 USER_REPORTED_FAIL\n7\tEND\tlost=0;io_error=0\n",encoding="utf-8")
    findings=diag.analyze(diag.read_client(manual),report([]),[])["findings"]
    assert any(f["code"]=="CITY_HOME_DEBIT_MISMATCH" and f["actual"]["observed"]=="500" for f in findings)
    assert any(f["code"]=="SCENARIO_USER_REPORTED_FAIL" and f["expected"]=="gold debit once" and len(f["evidence"])==2 for f in findings)
    left=dict(a,preflight=["source_revision="+"a"*40]);right=dict(b,preflight=["source_revision="+"b"*40])
    mismatch=diag.analyze(left,right,[authority,claim])
    assert mismatch["source_revision_mismatch"] and mismatch["results"][0]["drop"]=="NOT_VERIFIED"
print("PASS source-linked evidence, explicit upstream failure, scenario context, partial report recovery and diagnostic archive")
