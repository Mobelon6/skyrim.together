#!/usr/bin/env python3
"""Local-only PEX adapter for the inspected Skyrim 1.6.1170 Hearthfire script.

Does not contain or redistribute the game script. Use ONLY in the STM shared
property profile, after checking the winning PEX (including archive overrides).
"""
import argparse
import hashlib
import struct
from pathlib import Path

BASE_SHA256 = 'b48b088705c0542023ec805ebde61eae577f1d925accef27d7fe7f43d39853de'


def patch(b: bytes) -> bytes:
    if hashlib.sha256(b).hexdigest() != BASE_SHA256:
        raise ValueError('Unsupported winning BYOHHouseBuildingScript.pex; no changes made')
    # Offsets verified against the exact hash above. PEX Skyrim 3.2, big endian.
    u16 = lambda n: struct.pack('>H', n)
    u32 = lambda n: struct.pack('>I', n)
    get16 = lambda p: struct.unpack_from('>H', b, p)[0]
    get32 = lambda p: struct.unpack_from('>I', b, p)[0]
    new = ['STMCoopEnableRoomFurniture', 'STMCoopStewardRevision',
           '::STMCoopStewardRevision_var', 'stmDays', 'stmSequence', 'stmRooms']
    method, prop, cursor, days, seq, rooms = range(738, 744)
    integer, floating, empty = 47, 100, 1
    tmp_i, tmp_b, f_days = 474, 472, 476
    ident = lambda n: b'\x01' + u16(n)
    num = lambda n: b'\x03' + struct.pack('>i', n)
    boolean = lambda n: b'\x05' + bytes([n])
    def op(code, *args):
        return bytes([code]) + b''.join(args)
    # Parse just the copied method's instructions. Preserve all original
    # operands other than the shared-time input and the historical order mask.
    arity = [0]+[3]*9+[2]*5+[3]*5+[1,2,2,3,2,3,1,3,3,3,2,2,3,3,4,4]
    width = [1,3,3,5,5,2]
    pos = 21963
    original = []
    for _ in range(87):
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
    assert pos==22847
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
    old_lines = struct.unpack_from('>87H', b, 15603)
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
    mapping[87]=len(out)
    out.extend([op(13,ident(cursor),ident(seq)),op(26,boolean(1))]);lines.extend([0,0])
    for index,code,args,target in jumps:
        out[index]=op(code,*args,num(mapping[target]-index))
    assert all(out) and len(out)==len(lines)
    # Keep EnableRoomFurniture itself intact. Only its automatic invocation
    # in PlayerChangeLocation is replaced by assigning the unused Bool result.
    # The new entry is the same bytecode with the small input/cursor adaptation.
    new_method = (u16(method)+b[21836:21845]+u16(4)+b[21847:21851]
                  +u16(days)+u16(floating)+u16(seq)+u16(integer)+u16(rooms)+u16(integer)
                  +b[21851:21961]+u16(len(out))+b''.join(out))
    variable=u16(cursor)+u16(integer)+u32(0)+num(0)
    property_=u16(prop)+u16(integer)+u16(empty)+u32(0)+bytes([7])+u16(cursor)
    debug=b[15594:15598]+u16(method)+b[15600:15601]+u16(len(lines))+b''.join(u16(x) for x in lines)
    # All edits use original offsets and are applied backwards.
    edits=[(68,70,u16(744)),(14021,14021,b''.join(u16(len(s))+s.encode('ascii') for s in new)),
           (14030,14032,u16(get16(14030)+1)),(16558,16558,debug),
           (16584,16586,u16(get16(16584)+1)),(17612,17612,variable),
           (17612,17614,u16(get16(17612)+1)),(19005,19005,property_),
           (19009,19011,u16(get16(19009)+1)),
           (26241,26259,op(13,b[26248:26251],boolean(0))),
           (32798,32798,new_method)]
    # The call's third argument is the unused destination identifier.
    assert b[26248]==1
    obj_delta=sum(len(data)-(end-start) for start,end,data in edits if start>=16570)
    edits.append((16570,16574,u32(get32(16570)+obj_delta)))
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
