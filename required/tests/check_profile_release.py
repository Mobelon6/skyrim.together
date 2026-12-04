"""Run the actual release assembly function, including failure paths."""
import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import zipfile

tool = Path(__file__).resolve().parents[1] / "tools" / "assemble_profile_release.py"
sys.path.insert(0, str(tool.parent))
spec = importlib.util.spec_from_file_location("release", tool)
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    build, profile, output = (root / n for n in ("build.zip", "profile.zip", "release.zip"))
    sha = "a" * 40
    pex = b"synthetic test PEX"
    release.PROFILE_PEX_SHA256 = hashlib.sha256(pex).hexdigest()
    with zipfile.ZipFile(build, "w") as z:
        for name in release.REQUIRED:
            z.writestr(name, sha if name == release.REVISION else b"component")
        z.writestr(release.RUNTIME + "patch_steward.py", b"developer only")
        z.writestr(release.RUNTIME + "extra.dll", b"unchanged")
    with zipfile.ZipFile(profile, "w") as z:
        z.writestr(release.PEX, pex)
    for wrong in ("b" * 40, "invalid"):
        try:
            release.assemble(build, profile, output, wrong)
        except ValueError:
            pass
        else:
            raise AssertionError("incorrect revision accepted")
        assert not output.exists()
    # A missing shipped configuration is a packaging failure, even though
    # the server can generate defaults on startup.
    missing = root / "no-config.zip"
    config = release.RUNTIME + "config/STServer.ini"
    with zipfile.ZipFile(build) as src, zipfile.ZipFile(missing, "w") as dst:
        for entry in src.infolist():
            if entry.filename != config:
                dst.writestr(entry, src.read(entry))
    try:
        release.assemble(missing, profile, output, sha)
    except ValueError as exc:
        assert config in str(exc)
    else:
        raise AssertionError("missing STServer.ini accepted")
    assert not output.exists()
    release.assemble(build, profile, output, sha)
    with zipfile.ZipFile(output) as z:
        assert z.read(config) == b"component"
        assert z.read(release.PEX) == pex
        assert z.read(release.RUNTIME + "extra.dll") == b"unchanged"
        assert sha in z.read(release.MANIFEST).decode()
        assert release.RUNTIME + "patch_steward.py" not in z.namelist()
    output.unlink()
    with zipfile.ZipFile(profile, "w") as z:
        z.writestr(release.PEX, b"wrong")
    try:
        release.assemble(build, profile, output, sha)
    except ValueError:
        pass
    else:
        raise AssertionError("incorrect profile accepted")
    assert not output.exists()
print("PASS profile archive assembly: revision, required runtime, PEX hash, no developer patcher")
