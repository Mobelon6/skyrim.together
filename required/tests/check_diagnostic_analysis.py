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

def npc_event(player, epoch, stage, local, reason):
    return (f"STM npc trace: replica actor 100002, epoch {epoch}, player {player}, "
            f"stage {stage}, local {local}, reason {reason}")

npc_fields = ", form FA2E1, cell 2853, world 3C, base 0, pick 23A8A, dead false, local pick "
npc_sent = npc_event(20, 1, "snapshot-dispatched", "0", "server-send") + npc_fields + "0"
npc_assigned = npc_event(10, 1, "assignment-applied", "FA2E1", "local-simulator")
npc_wait = npc_event(20, 1, "snapshot-waiting", "0", "cell-unavailable") + npc_fields + "0"
npc_ready = npc_event(20, 1, "model-ready", "FE001123", "native-alive") + npc_fields + "23A8A"
npc_lost = npc_event(20, 1, "reference-unloaded", "FE001123", "native-remove-event")
npc_grant = npc_event(20, 2, "grant-issued", "0", "owner became unavailable")
npc_declined = npc_event(20, 2, "grant-declined", "0", "replica did not become ready")

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    def write(path,data):
        rows=["unix_ms\tstage\tevidence","1\tBEGIN\tbuild=x"]
        rows += ["2\tnative\t"+e for e in data["events"]]
        rows+=["3\tEND\tlost=0;io_error=0"]
        path.write_text("\n".join(rows)+"\n",encoding="utf-8")
    key="session 7, player 10, cursor 3"
    host_trade=[
        f"STM native trade deposit submitted: {key}, base AB, count 2, submitted true, reason none",
        f"STM native trade receipt applied: {key}, base AB, before 4, after 2",
        f"STM native trade receipt ack: {key}, sent true",
        f"STM native trade confirmed stock projected: {key}, receiver 10, applied true, refresh requested true",
    ]
    peer_received=f"STM native trade confirmed stock received: {key}, receiver 20, rows 1"
    peer_projected=f"STM native trade confirmed stock projected: {key}, receiver 20, applied true, refresh requested true"
    guest_fall=[
        "STM rescue state sent: player 20, token 1, down true, sent true",
        "STM rescue effect checked: player 20, token 1, cursor 4, authorized true, applied false",
    ]
    host_rescue=[
        "STM rescue peer fall received: peer 20, token 1, party members 2",
        "STM rescue peer activation: player 20, token 1, wallet ready true",
        "STM rescue open sent: player 20, token 1, sent true",
        "STM rescue menu opened: player 20, token 1, session 8",
    ]
    server_interactions=[
        f"STM native trade deposit checked: {key}, committed true, reason none",
        f"STM native trade stock acknowledged: {key}, peer 20, rows 1",
        "STM rescue authority accepted: player 20, token 1",
        "STM rescue open accepted: player 20, token 1, helper 10, session 8",
        "STM rescue authority blocked: player 10, token 1, reason party size 1",
    ]
    write(root/"host.tsv",report(a["events"]+host_trade+host_rescue+[npc_assigned]))
    write(root/"guest.tsv",report(b["events"]+[peer_received,peer_projected]+guest_fall+
                                  [npc_wait,npc_ready,npc_lost,npc_declined]))
    (root/"server.log").write_text("\n".join(["password=secret",authority,claim]+server_interactions+
                                         [npc_sent, npc_grant, npc_ready]),encoding="utf-8")
    out=root/"report.zip"
    subprocess.run([sys.executable,str(tool),str(root/"host.tsv"),str(root/"guest.tsv"),str(root/"server.log"),str(out)],check=True,capture_output=True)
    with zipfile.ZipFile(out) as z:
        assert set(z.namelist())=={"Results.json","Host.tsv","Guest.tsv","Server-events.log","MODEL-README.md"}
        result=json.loads(z.read("Results.json"))
        assert result["results"][0]["pickup"]=="PASS_OBSERVED"
        traces=result["interaction_traces"]
        deposit,=traces["deposits"]
        assert deposit["first_issue"] is None
        projection,=deposit["stages"]["peer_native_stock_projected"]["evidence"]
        assert projection["file"]=="Guest.tsv" and projection["fields"]["refresh"]=="true"
        accepted,blocked=traces["rescue"]
        assert accepted["first_issue"]=="potion_effect_checked"
        assert accepted["stages"]["potion_effect_checked"]["status"]=="REFUSED_OR_FAILED"
        assert accepted["stages"]["server_rescue_open"]["evidence"][0]["line"]==6
        assert blocked["player"]=="10" and blocked["stages"]["server_fall_accepted"]["status"]=="REFUSED_OR_FAILED"
        assert b"secret" not in z.read("Server-events.log")
        npc_default, = result["npc_replica_traces"]["actors"]
        assert result["npc_replica_traces"]["status"]=="EVIDENCE_ONLY" and npc_default["actor"]=="100002"
        origin_actor, guest_actor, guest_after_grant = npc_default["replicas"]
        assert origin_actor["player"]=="10" and origin_actor["events"][0]["file"]=="Host.tsv"
        assert guest_actor["player"]=="20" and guest_actor["epoch"]=="1"
        assert [row["fields"]["stage"] for row in guest_actor["events"]] == [
            "snapshot-waiting", "model-ready", "reference-unloaded", "snapshot-dispatched"]
        assert guest_actor["events"][1]["fields"]["pick"]=="23A8A"
        assert guest_actor["events"][1]["fields"]["local_pick"]=="23A8A"
        assert guest_actor["events"][1]["fields"]["local"]=="FE001123"
        assert guest_actor["events"][-1]["file"]=="Server-events.log"
        assert guest_after_grant["epoch"]=="2" and guest_after_grant["events"][0]["fields"]["stage"]=="grant-declined"
        assert guest_after_grant["events"][0]["fields"]["reason"]=="replica did not become ready"
        assert "model-ready" not in z.read("Server-events.log").decode()
    host=report(host_trade+host_rescue)
    guest=report([peer_received]+guest_fall)
    traces=diag.analyze(host,guest,server_interactions)["interaction_traces"]
    assert traces["deposits"][0]["first_issue"]=="peer_native_stock_projected"
    refused=server_interactions[0].replace("true, reason none","false, reason inventory ledger commit refused")
    deposit=diag.analyze(host,guest,[refused])["interaction_traces"]["deposits"][0]
    assert deposit["first_issue"]=="deposit_committed"
    assert deposit["stages"]["deposit_committed"]["evidence"][0]["fields"]["reason"]=="inventory ledger commit refused"
    assert diag.analyze(host,report(guest["events"],build="build=y"),server_interactions)["interaction_traces"]["status"]=="INCOMPATIBLE_CLIENT_BUILDS"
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
    assert diag.analyze(report([npc_assigned]),report([npc_ready],build="build=y"),[npc_sent])[
        "npc_replica_traces"]["status"]=="INCOMPATIBLE_CLIENT_BUILDS"
print("PASS source-linked evidence, explicit upstream failure, scenario context, partial report recovery and diagnostic archive")
