"""Verify schema-3 parsing, scoped correlation and honest result semantics."""
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

tool=Path(__file__).resolve().parents[1]/"tools/analyze_runtime_diagnostics.py"
sys.path.insert(0,str(tool.parent))
import analyze_runtime_diagnostics as diag

SHA="0123456789abcdef0123456789abcdef01234567"
LABELS=("Client-A/Report.tsv","Client-B/Report.tsv","Server/Report.tsv")
ROLES=("client","client","server")

def write(path,role,capture,events,*,sha=SHA,build="test",end=True,lost=0,io=0,clock=100):
    lines=[diag.HEADER,
           f"0\t{clock}\t0\tBEGIN\tschema=3;role={role};capture={capture};build={build};source_revision={sha}"]
    for seq,(stage,evidence) in enumerate(events,1):
        lines.append(f"{seq}\t{clock-seq}\t{seq}\t{stage}\t{evidence}")
    if end:
        n=len(events)+1
        lines.append(f"{n}\t{clock-n}\t{n}\tEND\tlost={lost};io_error={io}")
    path.write_text("\n".join(lines)+"\n",encoding="utf-8")

A=[("server_link","player=10 client_capture=101 server_capture=303"),
   ("drop_send","token=7 player=10 count=-2 drop=true sent=true"),
   ("trade_grant_result","session=12 grant=4 expected=2 actual=2"),
   ("trade_escrow_debit","session=12 grant=5 expected=2 actual=1"),
   ("world_reload_ready","player=10 token=5"),
   ("quest_stage_native","accepted=false form=12 stage=40"),
   ("user_problem","Гость не видит спутника")]
B=[("server_link","player=20 client_capture=202 server_capture=303"),
   ("drop_native_replica","token=7 expected=2 observed=2"),
   ("trade_grant_result","session=12 grant=4 expected=abc actual=abc"),
   ("home_lumber_native","known=false accepted=false actual=0 expected=12")]
S=[("participant_join","player=10 client_capture=101 server_capture=303 party=8"),
   ("participant_join","player=20 client_capture=202 server_capture=303 party=8"),
   ("drop_request","token=7 player=10 count=-2 drop=true"),
   ("trade_receipt_applied","session=12 grant=4 expected=2 actual=2"),
   ("participant_left","player=10 client_capture=101"),
   ("drop_request","token=7 player=10 count=-2 drop=true")]
with tempfile.TemporaryDirectory() as temp:
    root=Path(temp)
    paths=[root/"a.tsv",root/"b.tsv",root/"s.tsv"]
    def setup(a=A,b=B,s=S,**kw):
        write(paths[0],"client",101,a,clock=60000)
        write(paths[1],"client",202,b,clock=1000000,**kw)
        write(paths[2],"server",303,s,clock=20000)
    def reports():
        return [diag.read_report(p,label,role) for p,label,role in zip(paths,LABELS,ROLES)]
    setup()
    result=diag.analyze(reports())
    assert result["correlation"]["status"]=="CORRELATED"
    assert all(r["complete"] for r in result["sources"])
    assert all(s["status"]=="NOT_VERIFIED" for s in result["scenarios"])
    drop=next(g for g in result["traces"] if g["scenario"]=="DROP" and g["scope"]=="linked")
    assert len(drop["events"])==3 and drop["status"]=="NOT_VERIFIED" and not drop["missing_sources"]
    def findings(code):
        return [f for f in result["findings"] if f["code"]==code]
    assert findings("drop_native_replica")[0]["status"]=="PASS_OBSERVED"
    assert [f["status"] for f in findings("trade_grant_result")]==["PASS_OBSERVED","INCOMPLETE"]
    assert findings("trade_escrow_debit")[0]["status"]=="FAIL_OBSERVED"
    assert findings("world_reload_ready")[0]["status"]=="NOT_VERIFIED"
    assert findings("quest_stage_native")[0]["status"]=="BLOCKED"
    assert findings("home_lumber_native")[0]["status"]=="INCOMPLETE"
    assert findings("user_problem")[0]["status"]=="USER_REPORTED_FAIL"
    f=findings("drop_native_replica")[0]
    assert f["source"]["revision"]==SHA and f["source"]["path"].endswith("LiveDropClient.cpp")
    assert f["evidence"][0]["line"]==4 and f["evidence"][0]["seq"]==2
    for kwargs in ({"end":False},{"lost":1},{"io":1}):
        setup(**kwargs)
        r=diag.analyze(reports())
        assert r["correlation"]["status"]=="INCOMPLETE"
        assert not r["sources"][1]["complete"]
        assert any(f["code"]=="drop_native_replica" for f in r["findings"])
        assert all(g["status"]!="PASS_OBSERVED" for g in r["traces"])
    setup(sha="a"*40)
    assert diag.analyze(reports())["correlation"]["status"]=="NOT_VERIFIED"
    setup(b=B+[B[0]])
    assert not diag.analyze(reports())["correlation"]["windows"]
    setup(s=S+[("participant_join","player=30 client_capture=404 server_capture=303 party=8")])
    assert not diag.analyze(reports())["correlation"]["windows"]
    setup()
    with paths[1].open("a",encoding="utf-8") as out:out.write("torn record")
    assert not reports()[1]["complete"]
    setup()
    paths[1].write_text("raw unrelated secret\n",encoding="utf-8")
    r=diag.analyze(reports())
    assert r["correlation"]["status"]=="INCOMPLETE" and not r["sources"][1]["valid"]
    output=root/"result.zip"
    subprocess.run([sys.executable,str(tool),*map(str,paths),str(output)],check=True)
    with zipfile.ZipFile(output) as z:
        assert set(z.namelist())=={"Manifest.json","Results.json","MODEL-README.md",LABELS[0],LABELS[2]}
        assert json.loads(z.read("Results.json"))["schema_version"]==3
        assert b"raw unrelated secret" not in z.read("Results.json")
    setup()
    absent=diag.read_report(None,LABELS[2],"server")
    assert "SOURCE_MISSING" in absent["issues"]
    assert diag.analyze([*reports()[:2],absent])["correlation"]["status"]=="INCOMPLETE"
    marks=[("scenario_begin","id=DROP attempt=1"),
           ("drop_native_replica","token=9 expected=2 observed=2"),
           ("scenario_problem","id=DROP attempt=1 note=Стек появился с задержкой"),
           ("scenario_result","id=DROP attempt=1 status=USER_REPORTED_FAIL"),
           ("scenario_begin","id=DROP attempt=2"),
           ("scenario_result","id=DROP attempt=2 status=USER_OBSERVED"),
           ("scenario_begin","id=PERF attempt=3")]
    setup(a=A+marks)
    write(paths[0],"client",101,A+marks,clock=60000,end=False)
    r=diag.analyze(reports())
    attempts=r["guided_attempts"]
    assert [a["status"] for a in attempts]==["USER_REPORTED_FAIL","USER_OBSERVED","INCOMPLETE"]
    assert attempts[0]["problems"][0]["note"]=="Стек появился с задержкой"
    assert len(attempts[0]["event_refs"])==1 and not attempts[1]["event_refs"]
    assert attempts[2]["end"] is None and not attempts[2]["stream_complete"] and not r["marker_issues"]
    assert next(s for s in r["scenarios"] if s["id"]=="DROP")["status"]!="PASS_OBSERVED"
    setup(a=A+[("scenario_result","id=DROP attempt=5 status=USER_OBSERVED"),
               ("scenario_begin","id=DROP attempt=6"),
               ("scenario_result","id=DROP attempt=6 status=PASS_OBSERVED")])
    r=diag.analyze(reports())
    assert len(r["marker_issues"])==2 and r["guided_attempts"][0]["status"]=="INCOMPLETE"
# Verify plan ID parity and the actual bridge contract in the overlay sources.
source=tool.parents[2]/"src/Code"
header=(source/"common/DiagnosticPlan.h").read_text(encoding="utf-8")
component=(source/"skyrim_ui/src/app/components/settings/settings.component.ts").read_text(encoding="utf-8")
html=(source/"skyrim_ui/src/app/components/settings/settings.component.html").read_text(encoding="utf-8")
ids=re.findall(r'"([A-Z_]+)"',header.split("ScenarioIds{",1)[1].split("};",1)[0])
ui_ids=re.findall(r"\{id: '([A-Z_]+)'",component)
assert ids==ui_ids==list(diag.SCENARIOS)
assert all(f"diagnosticsAction({action})" in html for action in range(1,9))
bridge=(source/"client/Services/Generic/OverlayService.cpp").read_text(encoding="utf-8")
assert all(f"action=={action}" in bridge for action in range(1,9))
assert 'm_diagnosticPlan.Finish(recorder,"INCOMPLETE")' in bridge
print("PASS schema-3 diagnostics, local postconditions, membership, partial streams, manual evidence, plan/bridge contract and archive")
