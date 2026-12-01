"""Correlate two client reports and selected authoritative server events.

Developer-side analyzer; never changes the game, profile, or reports.
Usage: python analyze_runtime_diagnostics.py host.tsv guest.tsv STServerOut.log output.zip
"""
import argparse
import csv
import json
import re
import zipfile
from pathlib import Path
from diagnostic_findings import model_findings, model_readme

PATTERNS = {
    "origin": r"STM drop observed: handle [0-9A-Fa-f]+, base [0-9A-Fa-f]+, count (\d+), debit (-?\d+), token (\d+)",
    "sent": r"STM drop relay: token (\d+), count (-?\d+), drop (true|false), sent (true|false)",
    "authority": r"STM drop relay: token (\d+), applied count (-?\d+), projected drop (true|false), relayed (true|false)",
    "receiver": r"STM drop check: token (\d+), expected (\d+), observed (\d+), status (\w+)",
    "pickup": r"STM pickup check: token (\d+), native inventory credit (\d+), tracked remaining (\d+)",
    "claim": r"STM pickup authority: token (\d+), accepted (\d+), remaining (\d+)",
    "retire": r"STM pickup retire: token (\d+), expected (\d+), status (\w+)",
}
PATTERNS = {k: re.compile(v) for k,v in PATTERNS.items()}

def read_client(path):
    # Recover complete rows even after a crash truncates the final write.
    # A malformed or truncated row invalidates completeness, not the earlier evidence.
    with Path(path).open(encoding="utf-8-sig",errors="replace",newline="") as stream:
        if stream.readline().rstrip("\r\n")!="unix_ms\tstage\tevidence":
            raise ValueError(f"Invalid report header: {path}")
        rows=[];malformed=[];native_rows=[];marks=[];expectations={};active=None
        for line_no,line in enumerate(stream,2):
            cols=line.rstrip("\r\n").split("\t",2)
            if len(cols)!=3 or not cols[0].isdigit() or not line.endswith("\n") or "\ufffd" in line:
                malformed.append(line_no)
                continue
            row=dict(zip(("unix_ms","stage","evidence"),cols));rows.append(row)
            if row["stage"]=="scenario_begin":
                active=row["evidence"]
            elif row["stage"]=="scenario_result":
                marks.append({"line":line_no,"unix_ms":int(row["unix_ms"]),"scenario":active,"message":row["evidence"]})
                active=None
            elif row["stage"]=="scenario_expectation":
                case,_,expected=row["evidence"].partition(" ")
                expectations[case]=expected
            elif row["stage"]=="native":
                native_rows.append({"line":line_no,"unix_ms":int(row["unix_ms"]),"scenario":active,"message":row["evidence"]})
    begin = [r["evidence"] for r in rows if r["stage"]=="BEGIN"]
    end = [r["evidence"] for r in rows if r["stage"]=="END"]
    return {
        "build": begin[0] if len(begin)==1 else "",
        "preflight": [r["evidence"] for r in rows if r["stage"] in ("preflight","preflight_party")],
        "malformed_lines": malformed,
        "native_rows": native_rows,
        "scenario_marks": marks,
        "scenario_expectations": expectations,
        "complete": bool(not malformed and rows and rows[0]["stage"]=="BEGIN" and
                         rows[-1]["stage"]=="END" and len(begin)==1 and
                         begin[0].startswith("build=") and
                         end==["lost=0;io_error=0"]),
        "events": [r["evidence"] for r in rows if r["stage"]=="native"],
        "plugins": [r["evidence"] for r in rows if r["stage"]=="plugin_comparison"],
        "scenario_plan": [r["evidence"] for r in rows if r["stage"]=="scenario_plan"],
        "scenario_results": [r["evidence"] for r in rows if r["stage"]=="scenario_result"],
    }

def collect(lines, kinds):
    result = {}
    for line in lines:
        for kind in kinds:
            m = PATTERNS[kind].search(line)
            if not m:
                continue
            fields = m.groups()
            token = fields[-1] if kind=="origin" else fields[0]
            if token=="0":
                continue
            value = fields[:-1] if kind=="origin" else fields[1:]
            result.setdefault(token,{}).setdefault(kind,[]).append(value)
    return result

def analyze(host,guest,server):
    clients=[host,guest]
    events=[collect(c["events"],["origin","sent","receiver","pickup","retire"]) for c in clients]
    authority=collect(server,["authority","claim"])
    revisions=[next((x.split("=",1)[1] for x in c.get("preflight",[]) if x.startswith("source_revision=")),None) for c in clients]
    revision_mismatch=all(x is not None and x!="UNKNOWN" for x in revisions) and revisions[0]!=revisions[1]
    complete=all(c["complete"] for c in clients) and host["build"]==guest["build"] and bool(host["build"]) and not revision_mismatch
    results=[]
    for token in sorted(set(events[0])|set(events[1]),key=int):
        a,b=[e.get(token,{}) for e in events]
        origin=[i for i,e in enumerate((a,b)) if e.get("origin")]
        row={"token":token,"drop":"NOT_VERIFIED","pickup":"NOT_VERIFIED","reason":[]}
        if len(origin)!=1:
            row["reason"].append("missing or ambiguous origin")
            results.append(row)
            continue
        sender,receiver=(a,b) if origin==[0] else (b,a)
        row["origin"]="host" if origin==[0] else "guest"
        start=sender.get("origin",[])
        relay=sender.get("sent",[])
        auth=authority.get(token,{}).get("authority",[])
        # Pickups also emit send events. Restrict drop evidence to the native
        # outgoing drop flag, not later inventory credits.
        relay=[x for x in relay if x[1]=="true"]
        auth=[x for x in auth if int(x[0])<0]
        check=receiver.get("receiver",[])
        if not complete:
            row["reason"].append("client report interrupted, incomplete or different build")
        row["stage_evidence"]={"origin":len(start),"client_send":len(relay),"authority_relay":len(auth),"peer_native_stack":len(check)}
        # Explicit failures survive an absent downstream event. Repeated
        # attempts remain ambiguous rather than being silently collapsed.
        if len(relay)==1 and relay[0][2]=="false":
            row["drop"]="FAIL";row["reason"].append("client Send returned false")
        if len(auth)==1 and (auth[0][1]=="false" or auth[0][2]=="false"):
            row["drop"]="FAIL";row["reason"].append("authority did not project or relay requested ground stack")
        if len(check)==1 and check[0][2] in ("WRONG_BASE","WRONG_COUNT"):
            row["drop"]="FAIL";row["reason"].append("peer observed wrong base or count")
        if len(start)==len(relay)==len(auth)==len(check)==1:
            count,debit=map(int,start[0])
            sent_count,drop,sent=relay[0]
            applied,projected,relayed=auth[0]
            expected,observed,status=check[0]
            row["count"]=count
            if (sent=="false" or projected=="false" or relayed=="false" or
                status in ("WRONG_BASE","WRONG_COUNT") or
                int(sent_count)!=-count or int(applied)!=-count or int(expected)!=count):
                row["drop"]="FAIL"
                row["reason"].append("explicit send, authority or reference/count mismatch")
            elif complete and count>0 and debit==count and status=="MATCH" and int(observed)==count:
                row["drop"]="PASS_OBSERVED"
            else:
                row["reason"].append("local debit or remote reference not independently confirmed")
        else:
            row["reason"].append("missing or repeated drop evidence; no inferred success")
        claims=authority.get(token,{}).get("claim",[])
        pickers=[i for i,e in enumerate((a,b)) if e.get("pickup")]
        # First complete single-pickup scenario only. Partial/concurrent
        # pickup needs its own conservation test, not a guessed PASS.
        if len(claims)==1 and len(pickers)==1 and len(start)==1:
            picker,other=(a,b) if pickers==[0] else (b,a)
            credit=picker["pickup"]
            retire=other.get("retire",[])
            accepted,remaining=map(int,claims[0])
            count=int(start[0][0])
            if len(credit)==1 and len(retire)==1 and remaining==0:
                local,tracked=map(int,credit[0])
                expected,retired=retire[0]
                if retired in ("COUNT_MISMATCH","STILL_RESOLVES") or accepted!=count or local!=accepted:
                    row["pickup"]="FAIL"
                    row["reason"].append("single pickup credit/retirement mismatch")
                elif complete and row["drop"]=="PASS_OBSERVED" and tracked==0 and expected=="0" and retired=="REF_ABSENT":
                    row["pickup"]="PASS_OBSERVED"
        results.append(row)
    findings=model_findings(host,guest,server,results)
    # Tokenized explicit gate refusals are reported even without a receiving
    # event. Do not apply a pickup gate to a previous drop with the same token.
    for result in results:
        gates=[f for f in findings if f["code"] in ("DROP_SEND_BLOCKED","DROP_AUTHORITY_BLOCKED","DROP_RECEIVE_BLOCKED")
               and f["actual"].get("token")==result["token"] and f["actual"].get("drop")=="true"]
        if gates and result["drop"]=="NOT_VERIFIED":
            result["drop"]="FAIL"
            result["reason"].extend(f["code"]+": "+f["actual"].get("reason","") for f in gates)
    return {"schema_version":2,"repository":"Mobelon6/skyrim.together",
            "client_metadata":{role:{k:c.get(k) for k in ("build","complete","preflight","malformed_lines")} for role,c in zip(("host","guest"),clients)},
            "findings":findings,
            "source_revision_mismatch":revision_mismatch,
            "scope":"observed native drop and single full pickup only; source-linked diagnostics for additional observed failures; not visual validation or full game acceptance",
            "complete_compatible_client_reports":complete,
            "plugins":{"host":host["plugins"],"guest":guest["plugins"]},
            "results":results,
            "guided_scenarios":{role:{case:next((r.split(" ",1)[1] for r in c.get("scenario_results",[]) if r.startswith(case+" ")),"NOT_VERIFIED") for case in c.get("scenario_plan",[])}
                for role,c in zip(("host","guest"),clients)},
            "unexercised":"All other scenarios remain NOT_VERIFIED; absence of evidence is not PASS."}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("host","guest","server","output"):
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    if args.output.resolve() in {args.host.resolve(),args.guest.resolve(),args.server.resolve()}:
        parser.error("output must not overwrite an input")
    host,guest=read_client(args.host),read_client(args.guest)
    # Do not export the raw server log; select only known diagnostic lines.
    # Keep only recognized diagnostic payloads (no unrelated raw server log,
    # IP/password/chat). Preserve the message from its STM prefix.
    allowed=("STM drop relay:","STM pickup authority:","STM drop authority blocked:","STM checkpoint authority:",
             "STM could not persist quest progress","STM unique quest reward choice could not be committed",
             "STM keyword reward could not be committed","STM scripted travel record could not be committed",
             "STM steward arrival evidence:")
    server=[]
    for line in args.server.read_text(encoding="utf-8-sig",errors="replace").splitlines():
        for prefix in allowed:
            if prefix in line:
                # Preserve only the timestamp, not unrelated logger prefixes.
                stamp=re.search(r"\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}:\d{2}(?:[.,]\d+)?",line[:line.index(prefix)])
                server.append((stamp.group(0)+" | " if stamp else "")+line[line.index(prefix):])
                break
    report=analyze(host,guest,server)
    with zipfile.ZipFile(args.output,"x",compression=zipfile.ZIP_DEFLATED) as out:
        out.writestr("Results.json",json.dumps(report,indent=2,ensure_ascii=False))
        out.writestr("MODEL-README.md",model_readme(report))
        out.write(args.host,"Host.tsv")
        out.write(args.guest,"Guest.tsv")
        out.writestr("Server-events.log","\n".join(server)+"\n")
    print(json.dumps(report,ensure_ascii=False,indent=2))

if __name__=="__main__":
    main()
