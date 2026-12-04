#!/usr/bin/env python3
"""Developer-only assembly of a complete private profile archive.

The user-supplied/previously prepared profile PEX never enters the public
repository or the public CI artifact. No game script patching at installation.
"""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import re
import shutil
import zipfile

import patch_world_encounter

PROFILE_PEX_SHA256 = "049e4f8b69fb4c604e94469607d372bc04618b1b672cc0ae6f73c419d0b0037e"
PEX = "scripts/BYOHHouseBuildingScript.pex"
ENCOUNTER_PEX = "scripts/WETriggerScript.pex"
RUNTIME = "SkyrimTogetherReborn/"
REVISION = RUNTIME + "BUILD-REVISION.txt"
MANIFEST = RUNTIME + "RELEASE-MANIFEST.txt"
REQUIRED = {
    "SkyrimTogether.esp", "SkyrimTogetherQuestPatches.esp", "SkyrimCoopTrade.esp",
    RUNTIME + "SkyrimTogether.exe", RUNTIME + "SkyrimTogetherServer.exe",
    RUNTIME + "STServer.dll", RUNTIME + "TPProcess.exe",
    RUNTIME + "UI/index.html", RUNTIME + "INSTALL-COOP-RU.md",
    RUNTIME + "config/STServer.ini",
    REVISION,
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def index(archive):
    result = {}
    for entry in archive.infolist():
        name = entry.filename
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts or "\\" in name or ":" in name:
            raise ValueError(f"Unsafe archive path: {name}")
        key = name.casefold().rstrip("/")
        if key in result:
            raise ValueError(f"Duplicate archive entry: {name}")
        result[key] = entry
    return result


def assemble(build, profile, output, commit, encounter_script=None):
    if not re.fullmatch(r"[a-f0-9]{40}", commit):
        raise ValueError("Expected complete Git commit SHA")
    if output.exists():
        raise FileExistsError(output)
    encounter = patch_world_encounter.patch(encounter_script.read_bytes()) if encounter_script else None
    if encounter is not None and digest(encounter) != patch_world_encounter.PATCHED_SHA256:
        raise ValueError("Patched encounter script does not match the client guard")
    with zipfile.ZipFile(build) as src, zipfile.ZipFile(profile) as prev:
        files, old = index(src), index(prev)
        for name in REQUIRED:
            entry = files.get(name.casefold())
            if not entry or not entry.file_size or entry.is_dir():
                raise ValueError(f"Missing build component: {name}")
        if src.read(files[REVISION.casefold()]).decode("ascii").strip() != commit:
            raise ValueError("Build revision does not match the selected commit")
        entry = old.get(PEX.casefold())
        if not entry or entry.is_dir() or entry.file_size > 1024 * 1024:
            raise ValueError("Previously verified profile PEX not present")
        pex = prev.read(entry)
        if digest(pex) != PROFILE_PEX_SHA256:
            raise ValueError("Profile PEX hash is not the inspected variant")
        if src.testzip() is not None:
            raise ValueError("Corrupt CI archive")
        excluded = {PEX.casefold(), ENCOUNTER_PEX.casefold(), MANIFEST.casefold(), (RUNTIME+"patch_steward.py").casefold()}
        with output.open("xb") as target:
            try:
                with zipfile.ZipFile(target, "w", compression=zipfile.ZIP_DEFLATED,
                                     compresslevel=6, allowZip64=True) as dst:
                    for key, entry in files.items():
                        if key in excluded:
                            continue
                        if entry.is_dir():
                            dst.writestr(entry.filename, b"")
                        else:
                            with src.open(entry) as inp, dst.open(entry.filename, "w", force_zip64=True) as out:
                                shutil.copyfileobj(inp, out)
                    dst.writestr(PEX, pex)
                    manifest = f"STM commit: {commit}\nProfile PEX SHA256: {PROFILE_PEX_SHA256}\n"
                    if encounter is not None:
                        dst.writestr(ENCOUNTER_PEX, encounter)
                        manifest += f"Encounter PEX SHA256: {patch_world_encounter.PATCHED_SHA256}\n"
                    dst.writestr(MANIFEST, manifest)
                with zipfile.ZipFile(output) as dst:
                    out = index(dst)
                    if dst.testzip() is not None or digest(dst.read(PEX)) != PROFILE_PEX_SHA256:
                        raise ValueError("Corrupt output or incorrect PEX")
                    if encounter is not None and digest(dst.read(ENCOUNTER_PEX)) != patch_world_encounter.PATCHED_SHA256:
                        raise ValueError("Incorrect encounter script in output")
                    if not all(name.casefold() in out for name in REQUIRED):
                        raise ValueError("Incomplete output")
                    if any(key.endswith("/patch_steward.py") for key in out):
                        raise ValueError("Developer patcher in output")
            except BaseException:
                target.close()
                output.unlink(missing_ok=True)
                raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--profile", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--encounter-script", type=Path, help="Verified stock WETriggerScript.pex from the private profile")
    args = parser.parse_args()
    assemble(args.build, args.profile, args.output, args.commit, args.encounter_script)
    print("Complete private profile archive:", args.output)


if __name__ == "__main__":
    main()
