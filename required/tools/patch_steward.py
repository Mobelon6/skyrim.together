#!/usr/bin/env python3
"""Local-only PEX adapter for inspected Skyrim 1.6.1170 Hearthfire scripts.

Does not contain or redistribute the game script. Use ONLY in the STM shared
property profile, after checking the winning PEX (including archive overrides).
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import struct
from pathlib import Path

BASE_SHA256 = 'b48b088705c0542023ec805ebde61eae577f1d925accef27d7fe7f43d39853de'
PROFILE_SHA256 = '7aee810e7f2590aa27e435ea0f6fcede84f17f8e0e611e82f8a804fe21e7e1c5'


@dataclass(frozen=True)
class ScriptLayout:
    string_count: int
    string_end: int
    debug_count: int
    debug_end: int
    furnishing_debug: int
    object_size: int
    variable_count: int
    property_count: int
    property_end: int
    function_count: int
    furnishing_start: int
    furnishing_end: int
    arrival_call: int
    arrival_returns_bool: bool
    furnishing_locals: tuple[int, int, int]


LAYOUTS = {
    BASE_SHA256: ScriptLayout(
        string_count=68, string_end=14021,
        debug_count=14030, debug_end=16558, furnishing_debug=15594,
        object_size=16570, variable_count=16584,
        property_count=17612, property_end=19005, function_count=19009,
        furnishing_start=21834, furnishing_end=22847,
        arrival_call=26241, arrival_returns_bool=True,
        furnishing_locals=(474, 472, 476),
    ),
    PROFILE_SHA256: ScriptLayout(
        string_count=64, string_end=14218,
        debug_count=14227, debug_end=16779, furnishing_debug=15815,
        object_size=16791, variable_count=16805,
        property_count=17842, property_end=19248, function_count=19252,
        furnishing_start=31355, furnishing_end=32368,
        arrival_call=24156, arrival_returns_bool=False,
        furnishing_locals=(711, 709, 713),
    ),
}


def patch(b: bytes) -> bytes:
    layout = LAYOUTS.get(hashlib.sha256(b).hexdigest())
    if layout is None:
        raise ValueError('Unsupported winning BYOHHouseBuildingScript.pex; no changes made')
    # Offsets verified against the exact hashes above. PEX Skyrim 3.2, big endian.
    u16 = lambda n: struct.pack('>H', n)
    u32 = lambda n: struct.pack('>I', n)
    get16 = lambda p: struct.unpack_from('>H', b, p)[0]
    get32 = lambda p: struct.unpack_from('>I', b, p)[0]
    new = ['STMCoopEnableRoomFurniture', 'STMCoopStewardRevision',
           '::STMCoopStewardRevision_var', 'stmDays', 'stmSequence', 'stmRooms']
    string_count = get16(layout.string_count)
    method, prop, cursor, days, seq, rooms = range(string_count, string_count+len(new))
    string_ids = {}
    pos = layout.string_count+2
    for index in range(string_count):
        size = get16(pos)
        pos += 2
        string_ids.setdefault(b[pos:pos+size], index)
        pos += size
    assert pos == layout.string_end
    integer, floating, empty, bool_type = (string_ids[s] for s in (b'Int', b'Float', b'', b'Bool'))
    tmp_i, tmp_b, f_days = layout.furnishing_locals
    ident = lambda n: b'\x01' + u16(n)
    num = lambda n: b'\x03' + struct.pack('>i', n)
    boolean = lambda n: b'\x05' + bytes([n])
    def op(code, *args):
        return bytes([code]) + b''.join(args)

    def increment(offset, amount=1):
        return offset, offset+2, u16(get16(offset)+amount)

    source = layout.furnishing_start
    param_count = source + 11
    assert get16(param_count) == 1
    local_count = param_count + 6
    instruction_count = local_count + 2 + 4 * get16(local_count)
    count = get16(instruction_count)
    assert count == 87
    # Parse just the copied method's instructions. Preserve all original
    # operands other than the shared-time input and the historical order mask.
    arity = [0]+[3]*9+[2]*5+[3]*5+[1,2,2,3,2,3,1,3,3,3,2,2,3,3,4,4]
    width = [1,3,3,5,5,2]
    pos = instruction_count + 2
    original = []
    for _ in range(count):
        code = b[pos]; pos += 1
        args = []
        for _ in range(arity[code]):
            end = pos+width[b[pos]]; args.append(b[pos:end]); pos=end
        if code in (23,24,25):
            assert b[pos] == 3
            n = struct.unpack_from('>i', b, pos+1)[0]
            args.append(b[pos:pos+5]); pos+=5
            for _ in range(n):
                end=pos+width[b[pos]]; args.append(b[pos:end]); pos=end
        original.append((code,args))
    assert pos==layout.furnishing_end
    # One saved integer cursor for ordered furnishing steps across all plots.
    # Guard the new call, replace the local date calculation with server days,
    # gate rooms by already-paid orders at that journal position, then stamp
    # only at the end of the actual original function. No furniture selection,
    # EnableNoWait, recipe, AddItem, completion or flag logic is reimplemented.
    out = [op(1,ident(tmp_i),ident(cursor),num(1)),
           op(15,ident(tmp_b),ident(seq),ident(tmp_i)),
           op(21,ident(tmp_b),num(2)), op(26,boolean(0))]
    mapping = {}
    jumps = []
    lines = [0]*4
    old_lines = struct.unpack_from(f'>{count}H', b, layout.furnishing_debug+9)
    for i,(code,args) in enumerate(original):
        mapping[i]=len(out)
        if i==30:
            out.extend([op(9,ident(tmp_i),ident(rooms),num(2)),
                        op(7,ident(rooms),ident(rooms),num(2)),
                        op(15,ident(tmp_b),ident(tmp_i),num(1)), b''])
            jumps.append((len(out)-1,22,[ident(tmp_b)],84)); lines.extend([old_lines[i]]*4)
        if 5<=i<24:
            out.append(op(0))
        elif i==24:
            out.append(op(13,ident(f_days),ident(days)))
        elif code in (20,21,22):
            assert args[-1][0]==3
            target=i+struct.unpack_from('>i',args[-1],1)[0]
            jumps.append((len(out),code,args[:-1],target));out.append(b'')
        else:
            out.append(op(code,*args))
        lines.append(old_lines[i])
    mapping[count]=len(out)
    out.extend([op(13,ident(cursor),ident(seq)),op(26,boolean(1))]);lines.extend([0,0])
    for index,code,args,target in jumps:
        out[index]=op(code,*args,num(mapping[target]-index))
    assert all(out) and len(out)==len(lines)
    # Keep EnableRoomFurniture intact. Give the new entry its own Bool
    # return type because the original method in the profile PEX returns None.
    new_method = (u16(method)+u16(bool_type)+b[source+4:param_count]
                  +u16(4)+b[param_count+2:local_count]
                  +u16(days)+u16(floating)+u16(seq)+u16(integer)+u16(rooms)+u16(integer)
                  +b[local_count:instruction_count]+u16(len(out))+b''.join(out))
    variable=u16(cursor)+u16(integer)+u32(0)+num(0)
    property_=u16(prop)+u16(integer)+u16(empty)+u32(0)+bytes([7])+u16(cursor)
    debug_start = layout.furnishing_debug
    debug=b[debug_start:debug_start+4]+u16(method)+b[debug_start+6:debug_start+7]+u16(len(lines))+b''.join(u16(x) for x in lines)
    call = layout.arrival_call
    assert b[call] == 23 and b[call+7] == 1
    # A None-returning call has no result to initialize. In both variants
    # the one-instruction replacement preserves the caller's branch targets.
    skip_arrival = op(13,b[call+7:call+10],boolean(0)) if layout.arrival_returns_bool else op(0)
    # All edits use original offsets and are applied backwards.
    edits=[increment(layout.string_count, len(new)),
           (layout.string_end,layout.string_end,b''.join(u16(len(s))+s.encode('ascii') for s in new)),
           increment(layout.debug_count),(layout.debug_end,layout.debug_end,debug),
           increment(layout.variable_count),(layout.property_count,layout.property_count,variable),
           increment(layout.property_count),(layout.property_end,layout.property_end,property_),
           increment(layout.function_count),(call,call+18,skip_arrival),
           (len(b),len(b),new_method)]
    size = layout.object_size
    obj_delta=sum(len(data)-(end-start) for start,end,data in edits if start>=size)
    edits.append((size,size+4,u32(get32(size)+obj_delta)))
    for start,end,data in sorted(edits,key=lambda x:(x[0],x[1]),reverse=True):
        b=b[:start]+data+b[end:]
    return b


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=Path,help='winning original BYOHHouseBuildingScript.pex')
    parser.add_argument('output',type=Path,help='new loose PEX in a separate STM-only MO2 mod')
    args=parser.parse_args()
    result=patch(args.input.read_bytes())
    args.output.parent.mkdir(parents=True,exist_ok=True)
    with args.output.open('xb') as f:
        f.write(result)
    print('Created',args.output,'SHA256',hashlib.sha256(result).hexdigest())


if __name__=='__main__':
    main()
