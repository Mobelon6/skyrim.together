"""Analyze explicit opt-in STM schema-3 reports, without modifying input.

Developer-side usage (use '-' for an unavailable source):
  python analyze_runtime_diagnostics.py client-a.tsv client-b.tsv server.tsv output.zip
The player-facing export is a separate native feature.
"""
import argparse
import json
import re
import zipfile
from pathlib import Path
from diagnostic_findings import SCENARIOS, observations, ref, model_readme

HEADER="seq\tunix_ms\tmono_ms\tstage\tevidence"
REVISION=re.compile(r"[0-9a-fA-F]{40}")
STAGE=re.compile(r"[a-zA-Z0-9_]+")
FIELD=re.compile(r"([a-zA-Z_][a-zA-Z0-9_]*)=([^\s;]+)")
NUMBER=re.compile(r"[0-9]+")

def fields(text, separator=None):
    if separator is not None:
        parts=text.split(separator)
    else:
        parts=text.split()
    out={}
    for part in parts:
        match=FIELD.fullmatch(part)
        if not match or match[1] in out:
            return {}
        out[match[1]]=match[2]
    return out

def positive(value):
    return isinstance(value,str) and NUMBER.fullmatch(value) and int(value)>0

def read_report(path,label,role):
    result={"file":label,"role":role,"capture":None,"build":None,
            "source_revision":"UNKNOWN","valid":False,"complete":False,
            "issues":[],"events":[],"lost":None,"io_error":None}
    issues=result["issues"]
    if path is None:
        issues.append("SOURCE_MISSING")
        return result
    try:
        # Keep valid preceding records from interrupted writes; a malformed
        # line can never be silently treated as a complete stream.
        with Path(path).open("r",encoding="utf-8-sig",errors="replace",newline="") as stream:
            if stream.readline().rstrip("\r\n")!=HEADER:
                issues.append("UNSUPPORTED_HEADER")
                return result
            prior=-1
            prior_mono=None
            ended=False
            for line_no,line in enumerate(stream,2):
                parts=line.rstrip("\r\n").split("\t")
                if (not line.endswith("\n") or len(parts)!=5 or "\ufffd" in line
                    or any(not NUMBER.fullmatch(p) for p in parts[:3])
                    or not STAGE.fullmatch(parts[3])):
                    issues.append(f"MALFORMED_LINE:{line_no}")
                    continue
                seq,wall,mono=map(int,parts[:3])
                stage,evidence=parts[3:]
                if ended:
                    issues.append(f"AFTER_END:{line_no}")
                    continue
                if seq<=prior:
                    issues.append(f"NON_INCREASING_SEQUENCE:{line_no}")
                    continue
                if seq!=prior+1:
                    issues.append(f"SEQUENCE_GAP:{line_no}")
                if prior_mono is not None and mono<prior_mono:
                    issues.append(f"MONOTONIC_REGRESSION:{line_no}")
                prior,prior_mono=seq,mono
                if not result["valid"]:
                    meta=fields(evidence,";")
                    if stage!="BEGIN" or seq!=0 or meta.get("schema")!="3" or meta.get("role")!=role or not positive(meta.get("capture")):
                        issues.append("UNSUPPORTED_SCHEMA_OR_ROLE")
                        return result
                    result.update(valid=True,capture=meta["capture"],build=meta.get("build"))
                    revision=meta.get("source_revision","UNKNOWN")
                    result["source_revision"]=revision.lower() if REVISION.fullmatch(revision) else "UNKNOWN"
                    continue
                if stage=="BEGIN":
                    issues.append(f"DUPLICATE_BEGIN:{line_no}")
                    continue
                if stage=="END":
                    ended=True
                    end=fields(evidence,";")
                    for key in ("lost","io_error"):
                        value=end.get(key,"")
                        if NUMBER.fullmatch(value):
                            result[key]=int(value)
                        else:
                            issues.append(f"INVALID_END_{key.upper()}")
                    if result["lost"]!=0:issues.append("EVENTS_LOST_OR_UNKNOWN")
                    if result["io_error"]!=0:issues.append("IO_ERROR_OR_UNKNOWN")
                    continue
                result["events"].append({"seq":seq,"line":line_no,"mono_ms":mono,
                                         "stage":stage,"evidence":evidence,"fields":fields(evidence)})
            if not ended:issues.append("MISSING_END")
            if not result["valid"]:issues.append("MISSING_BEGIN")
            result["complete"]=result["valid"] and ended and not issues
    except OSError:
        issues.append("SOURCE_UNREADABLE")
    return result

def membership(reports):
    """Only join unambiguous single-capture windows. Reconnects or reused
    player IDs are deliberately not stitched across epochs by wall clock."""
    a,b,s=reports
    reasons=[]
    if not all(r["valid"] for r in reports):
        return {"status":"INCOMPLETE","reasons":["One or more schema-3 sources unavailable"],"windows":{}}
    if len({r["capture"] for r in reports})!=3:
        reasons.append("Capture IDs are not distinct")
    if len({r["source_revision"] for r in reports})!=1 or s["source_revision"]=="UNKNOWN":
        reasons.append("Source revision differs or is unknown")
    if len({r["build"] for r in reports})!=1 or not s["build"]:
        reasons.append("Build differs or is unknown")
    windows={}
    joins=[]
    players=[]
    parties=[]
    for c in (a,b):
        links=[row for row in c["events"] if row["stage"]=="server_link"]
        if len(links)!=1:
            reasons.append(c["file"]+": missing or repeated server link")
            continue
        link=links[0]; f=link["fields"]; player=f.get("player")
        if not positive(player) or f.get("client_capture")!=c["capture"] or f.get("server_capture")!=s["capture"]:
            reasons.append(c["file"]+": link identity mismatch")
            continue
        found=[row for row in s["events"] if row["stage"]=="participant_join" and
               row["fields"].get("client_capture")==c["capture"]]
        if len(found)!=1 or found[0]["fields"].get("player")!=player or found[0]["fields"].get("server_capture")!=s["capture"]:
            reasons.append(c["file"]+": server membership missing or ambiguous")
            continue
        join=found[0]; party=join["fields"].get("party")
        if not positive(party):
            reasons.append(c["file"]+": no confirmed party at join")
        players.append(player); parties.append(party)
        # Exclude rows after a stop/disconnect/rejoin boundary. World reload
        # can retain the socket; repeated links are deliberately ambiguous.
        end=next((row["seq"] for row in c["events"] if row["seq"]>link["seq"] and
                  (row["stage"]=="server_leave_request" or
                   (row["stage"]=="disconnected" and row["fields"].get("keep_session")!="true"))),None)
        leave=next((row["seq"] for row in s["events"] if row["seq"]>join["seq"] and
                    (row["stage"]=="capture_scope_end" or
                     (row["stage"]=="participant_left" and row["fields"].get("client_capture")==c["capture"]))),None)
        windows[c["file"]]={"start":link["seq"],"end":end,"player":player}
        joins.append((join["seq"],leave))
    if len(set(players))!=2 or len(set(parties))!=1:
        reasons.append("Distinct players in one confirmed party not established")
    if len(joins)==2:
        start=max(x[0] for x in joins)
        ends=[x[1] for x in joins if x[1] is not None]
        end=min(ends) if ends else None
        if end is not None and end<=start:reasons.append("Membership windows do not overlap")
        windows[s["file"]]={"start":start,"end":end}
        # A third/replaced participant is not an allowed paired scope.
        all_joins=[row for row in s["events"] if row["stage"]=="participant_join"]
        if len(all_joins)!=2:reasons.append("Server has additional or repeated participants")
    if reasons:
        return {"status":"NOT_VERIFIED","reasons":reasons,"windows":{}}
    return {"status":"CORRELATED" if all(r["complete"] for r in reports) else "INCOMPLETE",
            "reasons":[] if all(r["complete"] for r in reports) else ["One or more source streams incomplete"],
            "windows":windows}

# These keys identify *traces*, never establish success on their own.
TRACE_KEYS={
    "DROP":("token",),
    "TRADE":("session",),
    "NPC":("entity","epoch"),
    "TRAVEL":("rider","trip"),
    "RELOAD":("player","token"),
    "SAVE":("token",),
}
def trace_groups(reports,scope):
    groups={}
    windows=scope["windows"]
    for report in reports:
        if not report["valid"]:continue
        w=windows.get(report["file"])
        for row in report["events"]:
            stage,f=row["stage"],row["fields"]
            for scenario,keys in TRACE_KEYS.items():
                if stage not in SCENARIOS[scenario] or not all(positive(f.get(k)) for k in keys):
                    continue
                # F5/F9 save tokens can also be generated by independent
                # local saves; only paired protocol events correlate.
                eligible=scenario!="SAVE" or stage.startswith("paired_save_")
                # A report lacking a player field can still have local
                # evidence; do not attach it to a different participant.
                linked=bool(eligible and w and row["seq"]>w["start"] and
                            (w["end"] is None or row["seq"]<w["end"]))
                group_key=("linked" if linked else report["file"],scenario,tuple(f[k] for k in keys))
                group=groups.setdefault(group_key,{"scope":group_key[0],"scenario":scenario,
                                  "identity":dict(zip(keys,group_key[2])),"status":"NOT_VERIFIED","events":[]})
                group["events"].append({"stage":stage,"actual":f,"evidence":ref(report,row)})
    for group in groups.values():
        group["missing_sources"]=sorted({r["file"] for r in reports}-
                                       {e["evidence"]["file"] for e in group["events"]})
        # A trace is not necessarily a single attempt (e.g. repeat dialogue,
        # multiple deposits, successive pickups). Keep every occurrence.
        group["note"]="Identifier-matched evidence only; inspect order within each source. Missing stages are not proof of failure."
        if group["scope"]=="linked" and scope["status"]!="CORRELATED":
            group["status"]="INCOMPLETE"
    return list(groups.values())

def guided_attempts(report):
    """Preserve each local attempt, manual status and evidence interval.
    Do not infer completion from a missing result or merge attempts across PCs.
    """
    attempts,issues=[],[]
    active=None
    last=0
    for row in report["events"]:
        stage,f=row["stage"],row["fields"]
        if stage not in ("scenario_begin","scenario_result","scenario_problem"):
            continue
        if stage=="scenario_problem":
            match=re.fullmatch(r"id=([A-Z_]+) attempt=([0-9]+) note=(.*)",row["evidence"])
            f={"id":match[1],"attempt":match[2],"note":match[3]} if match else {}
        case,num=f.get("id"),f.get("attempt")
        if case not in SCENARIOS or not positive(num):
            issues.append({"reason":"INVALID_MARKER","evidence":ref(report,row)})
            continue
        n=int(num)
        if stage=="scenario_begin":
            if active is not None or n<=last:
                issues.append({"reason":"OVERLAPPING_OR_REPEATED_BEGIN","evidence":ref(report,row)})
                continue
            last=n
            active={"id":case,"attempt":n,"file":report["file"],"capture":report["capture"],
                    "begin":ref(report,row),"end":None,"status":"INCOMPLETE","problems":[]}
            attempts.append(active)
            continue
        if not active or active["id"]!=case or active["attempt"]!=n:
            issues.append({"reason":"UNMATCHED_MARKER","evidence":ref(report,row)})
            continue
        if stage=="scenario_problem":
            active["problems"].append({"status":"USER_REPORTED_FAIL","note":f["note"],"evidence":ref(report,row)})
            continue
        status=f.get("status")
        if status not in ("USER_OBSERVED","USER_REPORTED_FAIL","NOT_RUN","INCOMPLETE"):
            issues.append({"reason":"INVALID_MANUAL_RESULT","evidence":ref(report,row)})
            continue
        active["status"]=status
        active["end"]=ref(report,row)
        active=None
    # The intervals are same-source only. Incomplete streams remain
    # explicitly incomplete even if an individual manual marker survived.
    for attempt in attempts:
        start=attempt["begin"]["seq"]
        end=attempt["end"]["seq"] if attempt["end"] else None
        attempt["stream_complete"]=report["complete"]
        attempt["event_refs"]=[ref(report,row) for row in report["events"]
            if row["seq"]>start and (end is None or row["seq"]<end) and row["stage"] in SCENARIOS[attempt["id"]]]
    return attempts,issues

def analyze(reports):
    scope=membership(reports)
    findings=[finding for report in reports if report["valid"] for finding in observations(report)]
    traces=trace_groups(reports,scope)
    attempts,marker_issues=[],[]
    for report in reports:
        if report["valid"] and report["role"]=="client":
            local,issues=guided_attempts(report)
            attempts.extend(local)
            marker_issues.extend(issues)
    scenarios=[]
    for scenario,stages in SCENARIOS.items():
        counts={r["file"]:sum(row["stage"] in stages for row in r["events"]) for r in reports}
        relevant=[i for i,f in enumerate(findings) if f.get("scenario")==scenario]
        # All full scenarios require more than the isolated postconditions.
        # Without explicit guided execution, zero rows is NOT_VERIFIED,
        # not NOT_RUN; the user may have exercised uninstrumented actions.
        scenarios.append({"id":scenario,"status":"NOT_VERIFIED" if scope["status"]=="CORRELATED" else "INCOMPLETE",
                          "event_counts":counts,"finding_indices":relevant,
                          "manual_attempts":[i for i,a in enumerate(attempts) if a["id"]==scenario],
                          "missing_sources":[name for name,count in counts.items() if not count],
                          "note":"Full gameplay result not established; manual or additional native evidence required."})
    metadata=[{k:v for k,v in r.items() if k!="events"} for r in reports]
    return {"schema_version":3,"repository":"Mobelon6/skyrim.together",
            "sources":metadata,"correlation":scope,"findings":findings,
            "traces":traces,"scenarios":scenarios,
            "guided_attempts":attempts,"marker_issues":marker_issues}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("client_a","client_b","server","output"):
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    paths=[None if str(p)=="-" else p for p in (args.client_a,args.client_b,args.server)]
    if args.output.resolve() in {p.resolve() for p in paths if p is not None}:
        parser.error("output must not overwrite an input")
    reports=[read_report(p,label,role) for p,label,role in zip(
        paths,("Client-A/Report.tsv","Client-B/Report.tsv","Server/Report.tsv"),("client","client","server"))]
    result=analyze(reports)
    # Developer-side archive only. Never copy a raw server log or an input
    # with an unsupported header/schema. Valid partial reports are retained.
    with zipfile.ZipFile(args.output,"x",compression=zipfile.ZIP_DEFLATED) as out:
        out.writestr("Manifest.json",json.dumps({"schema_version":3,"sources":result["sources"],"correlation":result["correlation"]},ensure_ascii=False,indent=2))
        out.writestr("Results.json",json.dumps(result,ensure_ascii=False,indent=2))
        out.writestr("MODEL-README.md",model_readme(result))
        for p,r in zip(paths,reports):
            if r["valid"]:out.write(p,r["file"])
    print(json.dumps({"schema_version":3,"correlation":result["correlation"]["status"],
                      "findings":len(result["findings"]),"traces":len(result["traces"])},ensure_ascii=False))

if __name__=="__main__":
    main()
