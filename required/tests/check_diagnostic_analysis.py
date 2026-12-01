"""Check conservative multi-client evidence matching and archive output."""
import importlib.util
from pathlib import Path
import tempfile, subprocess, sys, zipfile, json
tool=Path(__file__).resolve().parents[1]/"tools/analyze_runtime_diagnostics.py"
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
        assert set(z.namelist())=={"Results.json","Host.tsv","Guest.tsv","Server-events.log"}
        assert json.loads(z.read("Results.json"))["results"][0]["pickup"]=="PASS_OBSERVED"
        assert b"secret" not in z.read("Server-events.log")
print("PASS independent client/authority correlation, fail/incomplete distinction and diagnostic archive")
