"""Inspect the actual staged standalone STM archive, not the historical donor.
Invoked after assembly by the existing Windows CI. No game installation or
profile data required. This is a package check, not an in-game acceptance test.
"""
import argparse
import configparser
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import stat
import struct
import zipfile

RUNTIME = "SkyrimTogetherReborn/"
PLUGINS = {"SkyrimTogether.esp", "SkyrimTogetherQuestPatches.esp", "SkyrimCoopTrade.esp"}
PE = {
    RUNTIME + "SkyrimTogether.exe", RUNTIME + "SkyrimSE.exe", RUNTIME + "STMHost.exe",
    RUNTIME + "SkyrimTogetherServer.exe", RUNTIME + "STServer.dll",
    RUNTIME + "TPProcess.exe", "SKSE/Plugins/STMCoSave.dll",
}
SCRIPTS = {"scripts/STMSettingsNative.pex", "scripts/STMConfigMenu.pex",
           "scripts/SkyrimTogetherPlayerAliasScript.pex",
           "scripts/SkyrimTogetherVerifyLaunchScript.pex", "scripts/SkyrimTogetherUtils.pex"}
REQUIRED = PLUGINS | PE | SCRIPTS | {
    RUNTIME + "UI/index.html", RUNTIME + "BUILD-REVISION.txt",
    RUNTIME + "UI/assets/i18n/en.json", RUNTIME + "UI/assets/i18n/ru.json",
    RUNTIME + "config/STServer.ini", "MCM/Config/SkyrimTogether/config.json",
    "MCM/Config/SkyrimTogether/settings.ini", "Seq/SkyrimTogether.seq", "Seq/SkyrimCoopTrade.seq",
    "INSTALL-COOP-RU.md", "GPL-3.0.txt", "TiltedEvolution-LICENSE.txt",
    "LICENSING.md",
}


def translation_leaves(value, prefix=""):
    if not isinstance(value, dict):
        raise ValueError(f"Invalid translation object: {prefix}")
    result = {}
    for key, text in value.items():
        name = f"{prefix}.{key}" if prefix else key
        if isinstance(text, dict):
            result.update(translation_leaves(text, name))
        elif isinstance(text, str) and text.strip():
            result[name] = text
        else:
            raise ValueError(f"Empty or invalid translation: {name}")
    return result


def check_translations(en, ru):
    en, ru = translation_leaves(en), translation_leaves(ru)
    if not en or en.keys() != ru.keys():
        raise ValueError(f"English/Russian translation key mismatch: {sorted(en.keys() ^ ru.keys())}")
    pattern = re.compile(r"\{\{\s*([^{}]+?)\s*\}\}")
    for key, english in en.items():
        russian = ru[key]
        for message in (english, russian):
            rest = pattern.sub("", message)
            if "{{" in rest or "}}" in rest:
                raise ValueError(f"Malformed translation placeholder: {key}")
        if sorted(pattern.findall(english)) != sorted(pattern.findall(russian)):
            raise ValueError(f"Translation placeholder mismatch: {key}")


def check_mcm(mcm, ini, config_pex, native_pex, seq):
    if mcm.get("modName") != "SkyrimTogether":
        raise ValueError("MCM registration mismatch")
    content = mcm.get("content", [])
    entries = [item for item in content if item.get("id")]
    settings = {item["id"]: item for item in entries}
    if len(settings) != len(entries):
        raise ValueError("Duplicate MCM setting ID")
    # The closed set from GameplaySetting.h and STMConfigMenu.psc, with
    # local-only options kept separate from server-authorized properties.
    shared = {
        "STM_Difficulty": "Difficulty", "STM_Greetings": "Greetings",
        "STM_PvP": "PvP", "STM_Calendar": "Calendar",
        "STM_AutoJoin": "AutoJoin", "STM_ConsoleCommands": "ConsoleCommands",
        "STM_TimeScale": "TimeScale", "STM_PeriodicSaveMinutes": "PeriodicSaveMinutes",
        "STM_PairQuickSaves": "PairQuickSaves", "STM_QuickSaveInitiator": "QuickSaveInitiator",
    }
    local = {"bPeerLocator:HUD": "ModSettingBool", "iQuickSlots:Saves": "ModSettingInt",
             "iPeriodicSlots:Saves": "ModSettingInt"}
    if set(settings) != set(shared) | set(local):
        raise ValueError("Unexpected MCM settings set")
    for setting, prop in shared.items():
        entry = settings[setting]
        options = entry["valueOptions"]
        expected_group = 2 if setting == "STM_QuickSaveInitiator" else 1
        if (options.get("sourceType") != "PropertyValueInt" or
                options.get("propertyName") != prop or entry.get("groupCondition") != expected_group):
            raise ValueError(f"Incorrect shared MCM property: {setting}")
    for setting, source_type in local.items():
        entry = settings[setting]
        if entry["valueOptions"].get("sourceType") != source_type or "groupCondition" in entry:
            raise ValueError(f"Incorrect local MCM property: {setting}")
    for setting, low, high in (("iQuickSlots:Saves", 0, 20), ("iPeriodicSlots:Saves", 1, 20),
                               ("STM_TimeScale", 0, 1000), ("STM_PeriodicSaveMinutes", 0, 120)):
        options = settings[setting]["valueOptions"]
        if (options.get("min"), options.get("max"), options.get("step")) != (low, high, 1):
            raise ValueError(f"Incorrect MCM slider range: {setting}")
    groups = {item.get("groupControl"): item.get("valueOptions", {}).get("propertyName")
              for item in content if item.get("type") == "hiddenToggle"}
    if groups != {1: "CanEdit", 2: "CanSelectQuickSaveInitiator", 99: "NeverEdit"}:
        raise ValueError("Incorrect MCM access groups")
    if len(settings["STM_Difficulty"]["valueOptions"]["options"]) != 6 or len(settings["STM_QuickSaveInitiator"]["valueOptions"]["options"]) != 3:
        raise ValueError("Incorrect MCM enum range")
    defaults = configparser.ConfigParser(interpolation=None, strict=True)
    defaults.read_string(ini.decode("utf-8-sig"))
    if not defaults.getboolean("HUD", "bPeerLocator"):
        raise ValueError("Unexpected marker default")
    for key, value in (("iQuickSlots", 5), ("iPeriodicSlots", 3)):
        if (defaults.getint("Saves", key) != value or
                settings[key + ":Saves"]["valueOptions"].get("defaultValue") != value):
            raise ValueError(f"Inconsistent local save default: {key}")
    # Basic compiled-script string checks, not a VM execution test.
    for prop in (*shared.values(), *groups.values(), "AccessState", "STMConfigMenu",
                 "MCM_ConfigBase", "RefreshSharedSettings", "ReadSharedSetting", "SubmitSharedSetting"):
        if prop.lower().encode("ascii") not in config_pex.lower():
            raise ValueError(f"MCM compiled script missing property or method: {prop}")
    for name in ("STMSettingsNative", "ReadSharedSetting", "SubmitSharedSetting"):
        if name.lower().encode("ascii") not in native_pex.lower():
            raise ValueError(f"MCM compiled native declaration missing: {name}")
    if seq != struct.pack("<II", 0x02003DD0, 0x02004DF4):
        raise ValueError("Incorrect MCM/start quest SEQ")


def check(archive, revision):
    if not re.fullmatch(r"[a-f0-9]{40}", revision):
        raise ValueError("Invalid source revision")
    with zipfile.ZipFile(archive) as z:
        entries = {}
        for entry in z.infolist():
            name = entry.filename.rstrip("/")
            p = PurePosixPath(name)
            if (not name or p.is_absolute() or "\\" in name or ":" in name or
                    any(part in ("", ".", "..") or part.startswith(".") for part in name.split("/"))):
                raise ValueError(f"Unsafe or hidden ZIP member: {name}")
            key = name.casefold()
            if key in entries:
                raise ValueError(f"Duplicate case-insensitive ZIP member: {name}")
            if stat.S_ISLNK(entry.external_attr >> 16):
                raise ValueError(f"Symlink ZIP member: {name}")
            entries[key] = entry
            if (any(part.casefold() in {"campaigns", "diagnostics", "overwrite", "saves"} for part in p.parts)
                    or p.suffix.lower() in {".ess", ".skse", ".dmp", ".log", ".pdb", ".lib", ".exp", ".py", ".ps1", ".bat", ".cmd"}
                    or p.name.lower() in {"plugins.txt", "loadorder.txt", "modlist.txt", "development-only.txt",
                                          "byohhousebuildingscript.pex", "wetriggerscript.pex"}
                    or p.name.lower().endswith("tests.exe")):
                raise ValueError(f"Unexpected development/private/profile file: {name}")

        def get(name):
            item = entries.get(name.casefold())
            if item is None or item.is_dir() or not item.file_size:
                raise ValueError(f"Missing/nonempty runtime component: {name}")
            return item

        for name in REQUIRED:
            get(name)
        root_plugins = {e.filename.lower() for e in entries.values()
                        if not e.is_dir() and PurePosixPath(e.filename).suffix.lower() in {".esp", ".esm", ".esl"}}
        if root_plugins != {name.lower() for name in PLUGINS}:
            raise ValueError(f"Unexpected game plugin set: {sorted(root_plugins)}")

        def read(name):
            return z.read(get(name))

        for name in PE:
            with z.open(get(name)) as f:
                if f.read(2) != b"MZ":
                    raise ValueError(f"Invalid PE executable: {name}")
        for name in PLUGINS:
            if read(name)[:4] != b"TES4":
                raise ValueError(f"Invalid plugin header: {name}")
        for name in SCRIPTS:
            if read(name)[:4] not in (b"\xfa\x57\xc0\xde", b"\xde\xc0\x57\xfa"):
                raise ValueError(f"Invalid compiled PEX header: {name}")
        if hashlib.sha256(read(RUNTIME+"SkyrimTogether.exe")).digest() != hashlib.sha256(read(RUNTIME+"SkyrimSE.exe")).digest():
            raise ValueError("Launcher alias is not the shipped STM executable")
        if read(RUNTIME+"BUILD-REVISION.txt").decode("ascii").strip() != revision:
            raise ValueError("Archive source revision mismatch")
        if RUNTIME.lower()+"stmcosave.dll" in entries:
            raise ValueError("Duplicate SKSE serialization DLL")
        check_translations(json.loads(read(RUNTIME+"UI/assets/i18n/en.json")),
                           json.loads(read(RUNTIME+"UI/assets/i18n/ru.json")))
        if read("Seq/SkyrimCoopTrade.seq")!=struct.pack("<I",0x0100083c) or "Обменяться".encode() not in read("SkyrimCoopTrade.esp"):
            raise ValueError("Missing or stale trade dialogue")
        check_mcm(json.loads(read("MCM/Config/SkyrimTogether/config.json")),
                  read("MCM/Config/SkyrimTogether/settings.ini"),
                  read("scripts/STMConfigMenu.pex"), read("scripts/STMSettingsNative.pex"),
                  read("Seq/SkyrimTogether.seq"))

        # Read the actual server-generated configuration, not a separate
        # hand-authored defaults file. Keep unsafe save defaults off until
        # connected retention/rotation are tested in the game.
        config = configparser.ConfigParser(interpolation=None, strict=True)
        config.read_string(read(RUNTIME+"config/STServer.ini").decode("utf-8-sig"))
        for section, key, expected in (
            ("Gameplay", "bPairQuickSaves", False),
            ("Gameplay", "bEnableDeathSystem", True),
            ("Gameplay", "bSyncPlayerCalendar", True),
            ("LiveServices", "bAnnounceServer", False),
            ("ModPolicy", "bAllowSKSE", True),
            ("ModPolicy", "bAllowMO2", True),
        ):
            if config.getboolean(section,key) != expected:
                raise ValueError(f"Unexpected shipped setting: {section}:{key}")
        if config.getint("Gameplay", "uPeriodicSaveMinutes") != 0:
            raise ValueError("Periodic save must remain opt-in for acceptance")
        for key in ("sPassword", "sAdminPassword"):
            if config.get("GameServer",key).strip().strip('"'):
                raise ValueError("Shipped configuration contains a password")
        if z.testzip() is not None:
            raise ValueError("Archive CRC failure")
        print(f"PASS standalone STM archive: {len(entries)} entries, exact revision, runtime, plugins, PEX/SEQ, MCM, locale assets, defaults, CRC")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive", type=Path)
    p.add_argument("revision")
    args = p.parse_args()
    check(args.archive,args.revision)
