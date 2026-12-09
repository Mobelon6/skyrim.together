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
import zipfile

RUNTIME = "SkyrimTogetherReborn/"
PLUGINS = {"SkyrimTogether.esp", "SkyrimTogetherQuestPatches.esp", "SkyrimCoopTrade.esp"}
PE = {
    RUNTIME + "SkyrimTogether.exe", RUNTIME + "SkyrimSE.exe",
    RUNTIME + "SkyrimTogetherServer.exe", RUNTIME + "STServer.dll",
    RUNTIME + "TPProcess.exe", "SKSE/Plugins/STMCoSave.dll",
}
SCRIPTS = {"scripts/STMSettingsNative.pex", "scripts/STMConfigMenu.pex",
           "scripts/SkyrimTogetherPlayerAliasScript.pex",
           "scripts/SkyrimTogetherVerifyLaunchScript.pex", "scripts/SkyrimTogetherUtils.pex"}
REQUIRED = PLUGINS | PE | SCRIPTS | {
    RUNTIME + "UI/index.html", RUNTIME + "BUILD-REVISION.txt",
    RUNTIME + "config/STServer.ini", "MCM/Config/SkyrimTogether/config.json",
    "MCM/Config/SkyrimTogether/settings.ini", "Seq/SkyrimTogether.seq",
    "INSTALL-COOP-RU.md", "GPL-3.0.txt", "TiltedEvolution-LICENSE.txt",
    "LICENSING.md",
}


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
        mcm = json.loads(read("MCM/Config/SkyrimTogether/config.json"))
        if mcm.get("modName") != "SkyrimTogether":
            raise ValueError("MCM registration mismatch")
        ids = {x.get("id") for x in mcm.get("content", [])}
        for setting in ("bPeerLocator:HUD", "iQuickSlots:Saves", "iPeriodicSlots:Saves",
                        "STM_PairQuickSaves", "STM_PeriodicSaveMinutes"):
            if setting not in ids:
                raise ValueError(f"Missing MCM setting: {setting}")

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
        print(f"PASS standalone STM archive: {len(entries)} entries, exact revision, runtime, plugins, PEX, MCM, defaults, CRC")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive", type=Path)
    p.add_argument("revision")
    args = p.parse_args()
    check(args.archive,args.revision)
