"""Conservative schema-3 rules for STM's actual native observations.

A result applies only to the named observation, not the entire gameplay
scenario. No rule infers a cause from missing messages or elapsed wall time.
"""
import re

CLIENT="src/Code/client/Services/Generic/"
SERVER="src/Code/server/Services/"
SAVE="src/Code/client/Games/SaveLoad.cpp"

# name, scenario, role, source, symbol, required outcome fields, expected
RULES = {
    "named_save_result": ("SAVE", "client", SAVE, "WriteNamed",
                          {"accepted":"true","files_confirmed":"true"}),
    "world_reload_ready": ("RELOAD", "client", CLIENT+"TransportService.cpp",
                           "HandleWorldReload", {}),
    "npc_native_ready": ("NPC", "client", CLIENT+"CharacterService.cpp",
                         "CharacterService::RunRemoteUpdates", {"actual_dead":"@expected_dead"}),
    "npc_leveled_finished": ("NPC", "client", CLIENT+"CharacterService.cpp",
                             "FinishLeveledConform", {"cancelled":"false","actual_pick":"@expected_pick"}),
    "trade_grant_result": ("TRADE", "client", CLIENT+"NativeTrade.cpp",
                           "OnMessage", {"actual":"@expected"}),
    "trade_escrow_debit": ("TRADE", "client", CLIENT+"NativeTrade.cpp",
                           "OnMessage", {"actual":"@expected"}),
    "trade_receipt_applied": ("TRADE", "server", SERVER+"TradeService.cpp",
                              "OnRequest", {"actual":"@expected"}),
    "trade_deposit_applied": ("TRADE", "server", SERVER+"TradeService.cpp",
                              "OnRequest", {"actual":"@expected"}),
    "trade_stock_projection": ("TRADE", "client", CLIENT+"NativeTrade.cpp",
                               "OnMessage", {"projected":"true"}),
    "trade_menu_observed": ("TRADE", "client", CLIENT+"NativeTrade.cpp",
                            "Update", {"bulk_ready":"true"}),
    "rescue_native_rise": ("RESCUE", "client", CLIENT+"PlayerService.cpp",
                           "RiseFromBleedout", {"life_state_verified":"true"}),
    "drop_native_replica": ("DROP", "client", CLIENT+"LiveDropClient.cpp",
                            "BindRemote", {"observed":"@expected"}),
    "container_native_snapshot": ("WORLD", "client", CLIENT+"ObjectService.cpp",
                                  "ApplySharedInventory", {"applied":"true"}),
    "container_pending_store": ("WORLD", "client", CLIENT+"ObjectService.cpp",
                                "KeepPendingInventory", {"stored":"true"}),
    "container_native_delta": ("WORLD", "client", CLIENT+"ObjectService.cpp",
                               "OnSharedInventoryDelta", {"delta":"@expected","applied":"true"}),
    "lock_native_readback": ("WORLD", "client", CLIENT+"ObjectService.cpp",
                             "ApplyNativeLockState", {"known":"true","actual_locked":"@expected_locked",
                                                     "actual_level":"@expected_level"}),
    "quest_unique_reward_debit": ("QUEST", "client", CLIENT+"QuestService.cpp",
                                  "ReceiveReward", {"remaining":"0"}),
    "home_build_remote_result": ("HOME", "client", CLIENT+"QuestService.cpp",
                                 "PumpCityPurchases", {"finish_ok":"true"}),
    "home_lumber_native": ("HOME", "client", CLIENT+"QuestService.cpp",
                           "PumpLumber", {"known":"true","accepted":"true","actual":"@expected"}),
    "personal_assignment": ("PERSONAL", "client", CLIENT+"NativeTrade.cpp",
                            "SetAssigned", {"confirmed":"true"}),
    "save_rotation_ess": ("SAVE", "client", SAVE, "RotateNamed", {"removed":"true"}),
}
# Refusal is an immediate observation, not necessarily a gameplay defect.
REFUSALS = {
    "drop_send": ("DROP", "client", CLIENT+"InventoryService.cpp", "drop_send", "sent", "false"),
    "trade_send": ("TRADE", "client", CLIENT+"NativeTrade.cpp", "trade_send", "sent", "false"),
    "quest_stage_native": ("QUEST", "client", CLIENT+"QuestService.cpp", "OnQuestUpdate", "accepted", "false"),
    "quest_held_stage_native": ("QUEST", "client", CLIENT+"QuestService.cpp", "ApplyNextHeldStage", "accepted", "false"),
    "native_load_return": ("RELOAD", "client", SAVE, "WithLoadBoundary", "accepted", "false"),
    "native_save_return": ("SAVE", "client", SAVE, "ObserveSave", "accepted", "false"),
    "world_reload_request": ("RELOAD", "client", CLIENT+"TransportService.cpp", "PrepareWorldFrame", "sent", "0"),
    "world_reload_timeout": ("RELOAD", "client", CLIENT+"TransportService.cpp", "PrepareWorldFrame", "token", None),
    "home_build_remote_unresolved": ("HOME", "client", CLIENT+"QuestService.cpp", "PumpCityPurchases", "token", None),
    "npc_spawn_unavailable": ("NPC", "client", CLIENT+"CharacterService.cpp", "OnCharacterSpawn", "entity", None),
}
# These are scopes for the future guided plan, not claims that all of the
# native results are currently measurable. Visual/manual limitations explicit.
SCENARIOS = {
    "CONNECT": ("connected", "server_link", "preflight"),
    "SAVE": ("named_save_result", "paired_save_notice", "paired_save_reply", "save_rotation_ess", "save_rotation_companion"),
    "RELOAD": ("quickload_selected", "native_load_begin", "native_load_return", "world_reload_request", "world_reload_ack", "world_reload_ready", "world_reload_timeout"),
    "NPC": ("npc_server_spawn", "npc_spawn_deferred", "npc_spawn_unavailable", "npc_native_ready", "npc_leveled_finished", "npc_owner_adopted", "npc_owner_server_transfer"),
    "CRIME_BRAWL": ("guard_native_claim",),
    "FOLLOWER": ("follower_state_receive", "follower_native_evaluate"),
    "QUEST": ("quest_native_stage_send", "quest_stage_native", "quest_stage_held", "quest_held_stage_native", "quest_fragment_observed", "quest_server_request", "quest_server_dispatch", "quest_unique_reward_debit"),
    "PERSONAL_PROGRESS": (),
    "DIALOGUE_UI": ("dialogue_choice_send", "dialogue_choice_received", "peer_hud_projection"),
    "DROP": ("drop_native_origin", "drop_send", "drop_request", "drop_relay_decision", "drop_receive", "drop_native_replica", "drop_pickup_applied", "drop_native_retire"),
    "WORLD": ("container_native_snapshot", "container_native_delta", "container_pending_store", "container_pending_restore", "container_server_snapshot", "container_server_catchup", "container_retired_delta", "lock_native_requested", "lock_native_readback"),
    "TRADE": ("trade_session_created", "trade_send", "trade_request", "trade_receive", "trade_menu_requested", "trade_menu_observed", "trade_escrow_move", "trade_deposit_applied", "trade_stock_projection", "trade_grant_dispatched", "trade_grant_result", "trade_receipt_applied", "trade_escrow_debit", "trade_session_close"),
    "RESCUE": ("rescue_native_down", "rescue_native_drink", "rescue_native_rise"),
    "HOME": ("home_build_observed", "home_build_local_confirmed", "home_build_remote_result", "home_build_remote_unresolved", "home_local_purchase_confirmed", "home_remote_purchase_confirmed", "home_room_confirmed", "home_trophy_result", "home_resident_apply", "home_steward_apply", "home_lumber_native", "home_lumber_server_balance"),
    "PERSONAL": ("personal_assignment", "personal_menu_requested", "personal_menu_observed"),
    "TRAVEL": ("travel_board_requested", "travel_answer_requested", "travel_invite_received", "travel_carriage_result_requested", "travel_fast_native_end", "travel_map_result_requested", "travel_server_open", "travel_server_accept", "travel_server_destination", "travel_server_dispatch", "travel_passenger_move_requested", "travel_native_move_requested", "native_cell_observed"),
    "SCRIPTED_TRAVEL": ("native_cell_observed",),
    "TIME": ("calendar_model_updated",),
    "PERF": ("world_update_interval",),
}

def ref(report,row):
    return {"file":report["file"],"capture":report["capture"],"seq":row["seq"],"line":row["line"]}

def source(report,path,symbol):
    sha=report["source_revision"]
    return {"revision":sha,"path":path,"symbol":symbol,
            "url":f"https://github.com/Mobelon6/skyrim.together/blob/{sha}/{path}" if sha!="UNKNOWN" else None}

def observations(report):
    results=[]
    for row in report["events"]:
        stage,f=row["stage"],row["fields"]
        if stage in RULES:
            scenario,role,path,symbol,expected=RULES[stage]
            if role!=report["role"]:continue
            if not expected:
                # Readiness is an observed state, not a paired F9 proof.
                status="NOT_VERIFIED"
            else:
                resolved={k:f.get(v[1:]) if v.startswith("@") else v for k,v in expected.items()}
                # Missing or nonnumeric/nonboolean values are not an
                # observed mismatch, and two malformed strings cannot PASS.
                def valid(value):
                    return isinstance(value,str) and (value in ("true","false") or re.fullmatch(r"-?\d+",value))
                if any(not valid(v) or not valid(f.get(k)) for k,v in resolved.items()):
                    status="INCOMPLETE"
                elif stage in ("home_lumber_native","lock_native_readback") and f.get("known")!="true":
                    status="INCOMPLETE"
                elif stage=="npc_leveled_finished" and f.get("cancelled")=="true":
                    status="BLOCKED"
                else:
                    status="PASS_OBSERVED" if all(f[k]==v for k,v in resolved.items()) else "FAIL_OBSERVED"
            results.append({"code":stage,"scenario":scenario,"status":status,
                            "scope":"single emitted postcondition; not a scenario verdict",
                            "expected":resolved if expected else {},"actual":f,"evidence":[ref(report,row)],
                            "source":source(report,path,symbol),
                            "next":"Inspect this native result and adjacent events at the recorded source revision; root cause not established."})
        elif stage in REFUSALS:
            scenario,role,path,symbol,key,value=REFUSALS[stage]
            if role==report["role"] and key in f and (value is None or f[key]==value):
                results.append({"code":stage,"scenario":scenario,"status":"BLOCKED",
                                "scope":"immediate recorded refusal or timeout; not a root cause",
                                "expected":{key:"not refused or timed out"},"actual":f,
                                "evidence":[ref(report,row)],"source":source(report,path,symbol),
                                "next":"Inspect prerequisites and nearby evidence; a deliberate guard may be correct."})
        elif stage=="user_problem":
            results.append({"code":stage,"status":"USER_REPORTED_FAIL","scope":"manual report, not automated evidence",
                            "actual":{"note":row["evidence"]},"evidence":[ref(report,row)]})
    return results

def model_readme(result):
    return """# STM runtime diagnostics — schema 3

Use Results.json together with the original opt-in Report.tsv files.
Evidence references use physical line and per-source sequence, not a shared
wall clock. Read the recorded source revision, file and symbol. A native
acceptance, server dispatch or HUD projection is not a completed gameplay
action. PASS_OBSERVED applies only to the explicit local postcondition.
BLOCKED is an immediate refusal, not necessarily a defect; absence of evidence
is not failure. Manual reports are separate. Missing END, lost events,
different builds or ambiguous membership restrict cross-source correlation.
No report automatically diagnoses a crash or verifies the entire mod.
"""
