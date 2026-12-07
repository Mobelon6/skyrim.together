#!/usr/bin/env python3
"""Append the original STM MCM registration quest to the pinned STR plugin.

No existing record or FormID is changed. The VMAD and player alias encoding
follow the inspected SkyrimTogetherVerifyLaunchWarning record in upstream
13ff0b5a (file blob a49e09d1). The runtime script is compiled separately from
STMConfigMenu.psc; SKI_PlayerLoadGameAlias is provided by the installed SkyUI.
This tool only operates on the build output, not on a user's installed Data.
"""
import argparse
import hashlib
import struct
from pathlib import Path

SOURCE_BLOB = "a49e09d1356437cab7e2842344cfae2f283be4d4"
QUEST_ID = 0x02004DF4
EXISTING_START = 0x02003DD0

def u16(n): return struct.pack("<H", n)
def u32(n): return struct.pack("<I", n)
def read32(b, pos): return struct.unpack_from("<I", b, pos)[0]
def sub(tag, value): return tag + u16(len(value)) + value
def z(s): return s.encode("ascii") + b"\0"
def w(s):
    v = s.encode("ascii")
    return u16(len(v)) + v
def script(name): return w(name) + b"\0" + u16(0)
def subs(data):
    pos = 0
    while pos < len(data):
        if pos + 6 > len(data):
            raise ValueError("truncated subrecord")
        size = struct.unpack_from("<H", data, pos + 4)[0]
        if pos + 6 + size > len(data):
            raise ValueError("invalid subrecord size")
        yield data[pos:pos+4], data[pos+6:pos+6+size], pos
        pos += 6 + size

def record(tag, form, data):
    return struct.pack("<4sIIIIHH", tag, len(data), 0, form, 0, 44, 0) + data

def records(data, start, end):
    pos = start
    while pos < end:
        if pos + 24 > end:
            raise ValueError("truncated record")
        tag, size = struct.unpack_from("<4sI", data, pos)
        stop = pos + (size if tag == b"GRUP" else 24 + size)
        if stop <= pos + 23 or stop > end:
            raise ValueError("invalid record size")
        yield tag, pos, stop
        pos = stop
    if pos != end:
        raise ValueError("invalid group boundary")

def make_quest():
    # Version 5 / object format 2, one quest script; zero fragments,
    # one actual player reference alias (id 0) with standard reload script.
    vmad = u16(5) + u16(2) + u16(1) + script("STMConfigMenu")
    vmad += b"\x02" + u16(0) + w("") + u16(1)
    vmad += u16(0) + u16(0) + u32(QUEST_ID)
    vmad += u16(5) + u16(2) + u16(1) + script("SKI_PlayerLoadGameAlias")
    # Same start-enabled service-quest DNAM as the pinned upstream example.
    data = sub(b"EDID", z("STMConfigMenuQuest")) + sub(b"VMAD", vmad)
    data += sub(b"DNAM", bytes.fromhex("110100ff0000000000000000"))
    data += sub(b"NEXT", b"") + sub(b"ANAM", u32(1))
    data += sub(b"ALST", u32(0)) + sub(b"ALID", z("PlayerAlias"))
    data += sub(b"FNAM", u32(0)) + sub(b"ALFR", u32(0x14))
    data += sub(b"VTCK", u32(0)) + sub(b"ALED", b"")
    return record(b"QUST", QUEST_ID, data)

def patch(data):
    # Fail closed on a different plugin revision: never guess a FormID
    # or patch a user's plugin. This intentionally supports the pinned build.
    digest = hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()
    if digest != SOURCE_BLOB:
        raise ValueError("Unexpected SkyrimTogether.esp revision; no changes made")
    top = list(records(data, 0, len(data)))
    if top[0][0] != b"TES4":
        raise ValueError("TES4 header missing")
    header_end = top[0][2]
    header = dict((tag, (value, pos)) for tag, value, pos in subs(data[24:header_end]))
    hedr, offset = header[b"HEDR"]
    version, count, next_id = struct.unpack("<fII", hedr)
    if next_id != QUEST_ID & 0xFFFFFF:
        raise ValueError("Reserved local form id changed")
    groups = [g for g in top if g[0] == b"GRUP" and data[g[1]+8:g[1]+12] == b"QUST"]
    if len(groups) != 1:
        raise ValueError("Expected one QUST group")
    _, qstart, qend = groups[0]
    existing = list(records(data, qstart + 24, qend))
    if any(read32(data, a + 12) == QUEST_ID for _, a, _ in existing):
        raise ValueError("MCM form id collision")
    template = next((data[a+24:b] for tag, a, b in existing if tag == b"QUST" and read32(data, a+12) == EXISTING_START), None)
    if template is None:
        raise ValueError("Pinned player alias template missing")
    template_subs = {tag: value for tag, value, _ in subs(template)}
    if template_subs.get(b"ALFR") != u32(0x14) or template_subs.get(b"DNAM") != bytes.fromhex("110100ff0000000000000000"):
        raise ValueError("Pinned service quest layout changed")
    quest = make_quest()
    changed = bytearray(data[:qend] + quest + data[qend:])
    struct.pack_into("<I", changed, qstart+4, qend-qstart+len(quest))
    struct.pack_into("<II", changed, 24+offset+6+4, count+1, next_id+1)
    # Verify original record bytes, group boundaries, alias, and FormIDs.
    after = list(records(changed, 0, len(changed)))
    new_q = next(g for g in after if g[0] == b"GRUP" and changed[g[1]+8:g[1]+12] == b"QUST")
    new_records = list(records(changed, new_q[1]+24, new_q[2]))
    if len(new_records) != len(existing)+1:
        raise ValueError("Quest group record count mismatch")
    for (_, a, b), (_, x, y) in zip(existing, new_records):
        if data[a:b] != changed[x:y]:
            raise ValueError("Existing quest bytes changed")
    if changed[new_records[-1][1]:new_records[-1][2]] != quest:
        raise ValueError("MCM registration record mismatch")
    # File-relative FormIDs, same master index as the native QUST records.
    # Only plugin-owned start-enabled quests; leave the vanilla T03 alone.
    seq = u32(EXISTING_START) + u32(QUEST_ID)
    return bytes(changed), seq

def check_pex(path):
    b = path.read_bytes()
    # Skyrim PEX is big-endian; version 3.x, game ID 1.
    if len(b) < 32 or b[:4] != bytes.fromhex("fa57c0de") or b[4] != 3 or b[6:8] != b"\0\1":
        raise ValueError("Not a Skyrim PEX")
    if b"STMConfigMenu" not in b or b"MCM_ConfigBase" not in b:
        raise ValueError("Compiled MCM script class/parent missing")

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("plugin", type=Path)
    ap.add_argument("seq", type=Path)
    ap.add_argument("--pex", type=Path)
    a = ap.parse_args()
    if a.pex:
        check_pex(a.pex)
    data, seq = patch(a.plugin.read_bytes())
    a.seq.parent.mkdir(parents=True, exist_ok=True)
    a.plugin.write_bytes(data)
    a.seq.write_bytes(seq)
    print("MCM quest 0x02004DF4 appended; all pre-existing QUST records preserved.")
