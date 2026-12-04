"""Model-readable, source-linked evidence, never a speculative root-cause engine."""
import re

CLIENT="src/Code/client/Services/Generic/"
SERVER="src/Code/server/Services/"
WORLD="src/Code/client/World.cpp"
SAVE="src/Code/client/Games/SaveLoad.cpp"
INVENTORY=CLIENT+"InventoryService.cpp"
AUTHORITY=SERVER+"InventoryService.cpp"
TRADE=CLIENT+"PartyTrade.cpp"
JOURNAL=CLIENT+"QuestJournal.cpp"

# Each rule describes an actual emitted branch or postcondition.
# source anchors are symbols, not potentially stale line numbers.
RULES=[
    ("DROP_SEND_BLOCKED", "LOOT-01", INVENTORY, "InventoryService::OnInventoryChangeEvent",
     r"STM drop relay: token (?P<token>\d+), blocked: (?P<reason>[^,]+)(?:, drop (?P<drop>true|false), count (?P<count>-?\d+))?",
     "Inventory event can be sent with valid transport, tracking and ownership.",
     "A client-side gate prevented sending. Inspect the event's tracked form and ownership state.", "CONFIRMED_GATE"),
    ("DROP_SEND_FAILED", "LOOT-01", INVENTORY, "InventoryService::OnInventoryChangeEvent",
     r"STM drop relay: token (?P<token>\d+), count (?P<count>-?\d+), drop (?P<drop>true|false), sent false",
     "Transport Send returns true.", "Check connection state and the transport send result; no later receive is required to identify this failure.", "CONFIRMED_FAILURE"),
    ("DROP_AUTHORITY_BLOCKED", "LOOT-01", AUTHORITY, "InventoryService::OnInventoryChanges",
     r"STM drop authority blocked: token (?P<token>\d+), reason (?P<reason>[^,]+), entity (?P<entity>\d+), epoch (?P<epoch>\d+), drop (?P<drop>true|false), count (?P<count>-?\d+)",
     "The authority accepts the operation and permits the requested projection.",
     "Inspect the named authority guard, configuration, entity, epoch and presence. A guard may be intentional; establish why its prerequisites failed.", "CONFIRMED_GATE"),
    ("DROP_AUTHORITY_RELAY_FAILED", "LOOT-01", AUTHORITY, "InventoryService::OnInventoryChanges",
     r"STM drop relay: token (?P<token>\d+), applied count (?P<count>-?\d+), projected drop (?P<projected>true|false), relayed false",
     "The authority's SendToPlayersInRange returns true.",
     "Inspect authoritative cell/presence and recipient selection. Return value alone does not establish the underlying network cause.", "CONFIRMED_FAILURE"),
    ("DROP_PROJECTION_DISABLED", "LOOT-01", AUTHORITY, "InventoryService::OnInventoryChanges",
     r"STM drop relay: token (?P<token>\d+), applied count (?P<count>-\d+), projected drop false, relayed (?P<relay>true|false)",
     "An ordinary drop is relayed as a ground reference, not only an inventory delta.",
     "Look for DROP_AUTHORITY_BLOCKED with the same token; inspect bEnableItemDrops, ownership, token and registry acceptance.", "CONFIRMED_CONDITION"),
    ("DROP_RECEIVE_BLOCKED", "LOOT-01", INVENTORY, "InventoryService::OnNotifyInventoryChanges",
     r"STM drop receive blocked: token (?P<token>\d+), reason (?P<reason>[^,]+), entity (?P<entity>\d+), epoch (?P<epoch>\d+), drop (?P<drop>true|false), count (?P<count>-?\d+)",
     "The peer resolves the correct actor/epoch and uses the ordinary drop route.",
     "Inspect receiving actor ownership and managed housing scope; do not bypass the guard without verifying its prerequisites.", "CONFIRMED_GATE"),
    ("DROP_STACK_MISMATCH", "LOOT-01", INVENTORY, "InventoryService::OnNotifyInventoryChanges / LiveDropClient::InspectStack",
     r"STM drop check: token (?P<token>\d+), expected (?P<expected>\d+), observed (?P<observed>\d+), status (?P<reason>WRONG_BASE|WRONG_COUNT)",
     "The real temporary ground reference has the expected base and stack count.",
     "Inspect the native drop result, base resolution and ExtraCount. The observed mismatch is not a diagnosis of the engine's internal cause.", "CONFIRMED_FAILURE"),
    ("DROP_STACK_UNAVAILABLE", "LOOT-01", INVENTORY, "InventoryService::OnNotifyInventoryChanges / LiveDropClient::InspectStack",
     r"STM drop check: token (?P<token>\d+), expected (?P<expected>\d+), observed (?P<observed>\d+), status (?P<reason>UNAVAILABLE)",
     "The returned handle resolves to a live matching reference.",
     "Inspect native handle, lifetime and delayed creation; absence at this sample alone is not proof of permanent disappearance.", "OBSERVATION_GAP"),
    ("PICKUP_RETIRE_MISMATCH", "LOOT-01", CLIENT+"LiveDropClient.cpp", "LiveDropClient::ApplyPickup",
     r"STM pickup retire: token (?P<token>\d+), expected (?P<expected>\d+), status (?P<reason>COUNT_MISMATCH|STILL_RESOLVES)",
     "The exact remote ground copy has the authorized remaining count or is absent.",
     "Inspect the resolved native reference and count after retirement.", "CONFIRMED_FAILURE"),
    ("PICKUP_CORRECTION_FAILED", "LOOT-01", INVENTORY, "InventoryService::OnNotifyInventoryChanges",
     r"STM ordinary pickup correction incomplete: token (?P<token>\d+), requested (?P<expected>\d+), removed (?P<observed>-?\d+)",
     "Excess local inventory credit is fully corrected.",
     "Inspect actual inventory delta and whether the item was consumed or transferred before correction.", "CONFIRMED_FAILURE"),
    ("TRADE_OPEN_REFUSED", "TRADE-01", TRADE, "NativeOpenFailed / OpenNative",
     r"STM native ContainerMenu open refused: (?P<reason>.+?) \(session (?P<session>\d+), shared target (?P<target>[0-9A-Fa-f]+)\)",
     "The native ContainerMenu opens for the intended exchange/container.",
     "Inspect the exact named guard in OpenNative/UpdateTrade and the corresponding native structure. Session and target are evidence, not proof of a deeper cause.", "CONFIRMED_GATE"),
    ("TRADE_RECOVERY_CONFLICT", "TRADE-02", TRADE, "OverlayService::OnTrade",
     r"Trade recovery conflict at receipt (?P<receipt>\d+): expected (?P<expected>-?\d+), found (?P<observed>-?\d+)",
     "Recovered local inventory matches the recorded receipt.",
     "Compare the receipt and exact inventory state; do not replay uncertain mutations.", "CONFIRMED_FAILURE"),
    ("TRADE_RECEIPT_UNCERTAIN", "TRADE-01", TRADE, "OverlayService::OnTrade",
     r"Trade receipt (?P<receipt>\d+) has uncertain local result; stop further trade until save recovery",
     "The receipt has a confirmed native inventory result.",
     "Inspect the native before/after counts and receipt; the guard stopped further trade.", "CONFIRMED_GATE"),
    ("RESCUE_EFFECT_UNCONFIRMED", "LIFE-01", TRADE, "OverlayService::OnTrade",
     r"Rescue receipt (?P<receipt>\d+) settled without confirmed effect; no replay or inventory credit",
     "The downed player's original healing effect is confirmed.",
     "Inspect the native effect and downed state; do not infer healing from potion consumption alone.", "OBSERVATION_GAP"),
    ("LOAD_DEFERRED", "SAVE-01", WORLD, "World::BeginSaveLoad",
     r"STM save load deferred: (?P<reason>.+)",
     "The native load can enter its save/load boundary.",
     "Inspect the world frame/teardown lock and actual native main thread identity. This proves a refused attempt, not the cause of a subsequent crash or profile reset.", "CONFIRMED_GATE"),
    ("LOAD_RESULT_FALSE", "SAVE-01", WORLD, "World::EndSaveLoad",
     r"STM save load returned; completed world load=false",
     "Native world load completed.",
     "Inspect actual-world versus outer request completion and neighboring events; this flag alone does not prove a failed load.", "CONFIRMED_CONDITION"),
    ("CHECKPOINT_SKIPPED", "REC-01", SAVE, "HookSaveRequest / WriteWithCheckpoint",
     r"STM checkpoint skipped: (?P<reason>.+)",
     "A successful native save is associated with an exact ESS checkpoint.",
     "Inspect the named capture/write/digest prerequisite. Native ESS success and checkpoint success are separate.", "CONFIRMED_GATE"),
    ("CHECKPOINT_LOCAL_WRITE_FAILED", "REC-01", JOURNAL, "CampaignCheckpointClient::Queue",
     r"STM checkpoint captured: campaign (?P<campaign>\d+), character (?P<character>\d+), digest (?P<digest>[0-9a-fA-F]{64}), durable false",
     "Exact checkpoint evidence is locally durable.",
     "The in-memory outbox may still deliver it. Match digest with server commit and replica confirmation before concluding loss.", "CONFIRMED_FAILURE"),
    ("CHECKPOINT_REJECTED", "REC-01", JOURNAL, "CampaignCheckpointClient::Queue",
     r"STM checkpoint (?:rejected: |conflicts with )(?P<reason>.+)",
     "Checkpoint identity/history and immutable metadata are compatible.",
     "Inspect the exact identity, journal prefix and previous digest record.", "CONFIRMED_GATE"),
    ("CHECKPOINT_AUTHORITY_REFUSED", "REC-01", SERVER+"QuestJournal.cpp", "Campaign replication checkpoint publish",
     r"STM checkpoint authority: campaign (?P<campaign>\d+), character (?P<character>\d+), digest (?P<digest>[0-9a-fA-F]{64}), result REFUSED, journal_code (?P<journal_code>\d+)",
     "The authority commits or recognizes the exact checkpoint.",
     "Resolve the numeric CampaignJournal::Result in the recorded source revision and inspect Publish's identity/history checks.", "CONFIRMED_FAILURE"),
    ("REPLICA_HISTORY_REFUSED", "REC-02", JOURNAL, "Campaign replica poll/import",
     r"Campaign replica refused server history(?P<reason>.*)",
     "Replica history matches the authoritative prefix.",
     "Inspect campaign identities and journal prefix; do not reset divergent history automatically.", "CONFIRMED_GATE"),
    ("NATIVE_CRASH", "SAVE-01", "", "Native process",
     r"VectoredExceptionHandler: (?P<reason>crash occurred.*|exception code.*)",
     "No native exception terminates the game.",
     "Obtain the matching crash stack/minidump. Temporal proximity is not proof of the crash cause.", "OBSERVATION_GAP"),
]
RULES += [
    ("PHYSICAL_STAGE_TIMEOUT","Q-14",CLIENT+"QuestService.cpp","FlushPhysicalQuestStages",
     r"STM physical stage observation timed out (?P<quest>[0-9A-Fa-f]+):(?P<stage>\d+)",
     "Native physical stage classification completes.",
     "Inspect the quest fragment's pending observation and native completion callbacks.", "OBSERVATION_GAP"),
    ("QUEST_BRANCH_CONFLICT","Q-01",CLIENT+"QuestService.cpp","ApplyNextHeldStage / QuestService::OnQuestUpdate",
     r"STM quest (?P<quest>[0-9A-Fa-f]+): local branch excludes shared stage (?P<stage>\d+)",
     "The shared stage is compatible with the local branch.",
     "Inspect both clients' actual quest stages, branch conditions and instance/target evidence; do not force excluded fragments.", "CONFIRMED_GATE"),
    ("QUEST_STAGE_NOT_REACHED","Q-01",CLIENT+"QuestService.cpp","ApplyNextHeldStage",
     r"Held quest (?P<quest>[0-9A-Fa-f]+) stage (?P<stage>\d+) not reached; retaining it for retry",
     "Applying the held stage reaches that stage in Skyrim.",
     "Inspect native stage call, fragment and local quest state; later retries may still succeed.", "CONFIRMED_CONDITION"),
    ("BRAWL_POSE_TIMEOUT","NPC-01",CLIENT+"CoopInteraction.cpp","VerifyStanding",
     r"Co-op encounter (?P<session>\d+): pose verification expired \(actor (?P<actor>[0-9A-Fa-f]+), model loaded (?P<model>true|false), rebuilt (?P<rebuilt>true|false)\)",
     "The recovered NPC is observed standing.",
     "Inspect model/animation graph and native bleedout state of this actor/session; timeout is not proof of death.", "OBSERVATION_GAP"),
    ("SLEEP_BONUS_HANDLER_MISSING","TIME-01",CLIENT+"CalendarService.cpp","CalendarService::OnTimeUpdate",
     r"STM: eligible shared sleep has no verified local bonus handler",
     "The eligible player's native sleep benefit has a verified handler.",
     "Inspect the actual local sleep effect and handler rather than synthesizing a bonus.", "CONFIRMED_GATE"),
    ("CITY_HOME_DEBIT_MISMATCH","HOME-01",CLIENT+"PartyHome.cpp","UpdateCityHomes",
     r"STM city house (?P<cell>[0-9A-Fa-f]+): expected debit (?P<expected>-?\d+), observed (?P<observed>-?\d+)",
     "Native housing gold debit matches the agreed payer/waiver.",
     "Inspect exact TIF execution, charge context and real gold delta.", "CONFIRMED_FAILURE"),
    ("CITY_HOME_TIF_REJECTED","HOME-01",CLIENT+"PartyHome.cpp","UpdateCityHomes",
     r"STM TIF operation (?P<cell>[0-9A-Fa-f]+): dispatch rejected; no fallback",
     "The native furniture/purchase fragment can be invoked safely.",
     "Inspect the winning TIF and its dispatch prerequisites, without executing a second fallback after rejection.", "CONFIRMED_GATE"),
    ("QUEST_PERSIST_FAILED","Q-01",SERVER+"QuestService.cpp","QuestService (authoritative quest progression)",
     r"STM could not persist quest progress (?P<quest>[0-9A-Fa-f:]+)",
     "The authoritative quest transition is recorded.",
     "Inspect the actual journal result and progression request for that quest.", "CONFIRMED_FAILURE"),
    ("QUEST_REWARD_COMMIT_FAILED","Q-13",SERVER+"QuestService.cpp","authoritative reward commit",
     r"STM (?P<reason>unique quest reward choice|keyword reward) could not be committed",
     "The agreed reward choice/result is committed.",
     "Inspect the corresponding journal commit and reward identity; do not duplicate the reward.", "CONFIRMED_FAILURE"),
    ("SCRIPTED_TRAVEL_COMMIT_FAILED","TRAVEL-01",SERVER+"QuestService.cpp","authoritative scripted travel commit",
     r"STM scripted travel record could not be committed",
     "Required shared travel evidence is committed.",
     "Inspect the initiating quest stage and authoritative journal result.", "CONFIRMED_FAILURE"),
]
RULES=[(*r[:4],re.compile(r[4]),*r[5:]) for r in RULES]

def evidence_rows(client, filename):
    # Synthetic test fixtures may supply only events; real reports include
    # their original row indexes, timestamp and local scenario boundaries.
    if "native_rows" in client:
        return [dict(row,file=filename) for row in client["native_rows"]]
    return [{"file":filename,"line":None,"unix_ms":None,"scenario":None,"message":m}
            for m in client["events"]]

def server_rows(server):
    return [{"file":"Server-events.log","line":i,"unix_ms":None,"scenario":None,
             "time_text":m.split(" | ",1)[0] if " | " in m else None,"message":m}
            for i,m in enumerate(server,1)]

def model_findings(host,guest,server,results):
    findings=[]
    evidence=evidence_rows(host,"Host.tsv")+evidence_rows(guest,"Guest.tsv")+server_rows(server)
    for row in evidence:
        for code,case,path,symbol,pattern,expected,next_check,certainty in RULES:
            if path.startswith(SERVER)!=(row["file"]=="Server-events.log"):
                continue
            match=pattern.search(row["message"])
            if not match:
                continue
            fields={k:v for k,v in match.groupdict().items() if v is not None}
            findings.append({"code":code,"scenario_family":case,"active_scenario":row["scenario"],
                "certainty":certainty,"source":{"path":path or None,"symbol":symbol},
                "expected":expected,"actual":fields or {"message":match.group(0)},
                "evidence":[row],"next_check":next_check,
                "root_cause":"UNDETERMINED; confirmed observation or immediate guard only"})
    # Preserve missing-stage localization separately from explicit errors.
    # Do not claim a missing downstream event establishes a particular bug.
    for result in results:
        if result["drop"]!="NOT_VERIFIED":
            continue
        token=result["token"]
        matching=[r for r in evidence if re.search(r"\btoken "+re.escape(token)+r"\b",r["message"])]
        findings.append({"code":"DROP_EVIDENCE_INCOMPLETE","scenario_family":"LOOT-01",
            "active_scenario":None,"certainty":"OBSERVATION_GAP",
            "source":{"path":None,"symbol":"native origin -> client send -> server -> peer native stack"},
            "expected":"Unambiguous correlated evidence for every stage.",
            "actual":{"token":token,"reasons":result["reason"],"stage_evidence":result.get("stage_evidence",{})},
            "evidence":matching,"next_check":"Inspect the first missing or ambiguous stage; missing log evidence is not proof that execution never occurred.",
            "root_cause":"UNDETERMINED"})
    # Every explicitly reported player failure stays visible, even if the
    # subsystem has no automated postcondition yet.
    for client,filename in ((host,"Host.tsv"),(guest,"Guest.tsv")):
        for mark in client.get("scenario_marks",[]):
            if not mark["message"].endswith(" USER_REPORTED_FAIL"):
                continue
            case=mark["message"].split(" ",1)[0]
            related=[r for r in evidence if r["file"]==filename and r["scenario"]==case]
            findings.append({"code":"SCENARIO_USER_REPORTED_FAIL","scenario_family":case,"active_scenario":case,
                "certainty":"OBSERVATION_GAP","source":{"path":None,"symbol":None},
                "expected":client.get("scenario_expectations",{}).get(case,"See agreed scenario in DiagnosticPlan.h"),
                "actual":{"reported":"USER_REPORTED_FAIL","native_rows_in_scenario":len(related)},
                "evidence":[dict(mark,file=filename)]+related[-30:],
                "next_check":"Inspect source-linked findings in this scenario, then its complete TSV interval. If none establish a cause, ask for the specific missing observation or instrument that native path.",
                "root_cause":"UNDETERMINED; player-reported failure is not an automatic causal finding"})
    return findings

def model_readme(report):
    return """# STM diagnostic handoff

Analyze Results.json first, then inspect the cited Host.tsv, Guest.tsv and
Server-events.log lines. Match the exact source_revision from the package
to the repository Mobelon6/skyrim.together; build tags alone may be ambiguous.
Each finding includes a stable source symbol, expected/observed data, the
local scenario (when known), and the actual evidence. Server line numbers
refer to the filtered archive, not the original log.

interaction_traces groups deposits by trade session, sending player and
receipt cursor, and rescue by fallen player and fall token. Check
first_issue and the evidence under stages for missing and refused steps.
A projected buffer means the native container was verified against the
snapshot. A refresh request does not prove that the menu displayed it.
A checked potion effect does not establish the reported remote pose.
Use client reports and the server log from the same play session.

npc_replica_traces groups NPC observations by server actor ID, ownership
epoch and player ID. Local FormIDs can differ across clients. A dispatched
snapshot is an outbound server call. A model-ready event observes native
3D and completed replica setup. Epoch zero means the epoch was invalid or
unavailable. Read each source in its own row order. Actor and player IDs
are process-local, so do not join records from different server runs.

CONFIRMED_FAILURE means an observed postcondition/API result failed.
CONFIRMED_GATE means the named branch refused an operation, possibly correctly.
CONFIRMED_CONDITION is an observed state, not necessarily a failure.
OBSERVATION_GAP means evidence is insufficient. None of these by itself
proves an underlying root cause. Do not equate USER_OBSERVED with PASS.
Do not infer a crash cause from temporal proximity, or claim uninstrumented
scenarios passed. Preserve the existing game behavior; repair proven defects.
Review missing or incomplete reports, then request only the specific
additional evidence needed. Never rewrite ESS or MO2 plugin lists to hide
a discrepancy.

The recorder does not verify physical MO2 files, visual state, all scenarios,
or persistence of buffered events after an abrupt crash.
"""
