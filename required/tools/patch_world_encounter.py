"""Adapt one verified stock Skyrim SE encounter script for a private STM package."""

import hashlib
import struct
from pathlib import Path

STOCK_SHA256 = "99da9a2ee8e07f2554c252fdc8e6867445d1a34b7bb1bb8f810f1a6e4f44d841"
PATCHED_SHA256 = "0d5536c65b63195224c1718d9c444dc079161ee544c1cde602ebbea01d406fcc"
GATE = b"STMEncounterGate"
RUN = b"STMRunEncounter"
ARITY = [0] + [3]*9 + [2]*5 + [3]*5 + [1,2,2,3,2,3,1,3,3,3,2,2,3,3,4,4]
WIDTH = [1,3,3,5,5,2]


def patch(script):
    if hashlib.sha256(script).hexdigest() != STOCK_SHA256:
        raise ValueError("Unsupported winning WETriggerScript.pex")

    def word(number):
        return struct.pack(">H", number)

    def read_word(offset):
        return struct.unpack_from(">H", script, offset)[0]

    def ident(index):
        return b"\x01" + word(index)

    def integer(number):
        return b"\x03" + struct.pack(">i", number)

    # Offsets refer to the exact stock script above. Existing metadata and
    # the complete original StartEncounter/ReArmTrigger bodies stay in place.
    strings = {}
    offset = 62
    for index in range(read_word(60)):
        size = read_word(offset)
        strings[script[offset+2:offset+2+size]] = index
        offset += 2+size
    assert offset == 1995
    gate = read_word(60)
    run, operation, nonce = range(gate+1, gate+4)
    self_arg = ident(strings[b"self"])
    result = ident(strings[b"::temp9"])

    def call(op, nonce_arg):
        return b"\x17" + ident(gate) + self_arg + result + integer(2) + integer(op) + nonce_arg

    # Read the original instructions so the disabled-path notification can
    # be inserted without altering any of the original conditional branches.
    offset = 3032
    instructions = []
    for _ in range(read_word(3030)):
        start = offset
        op = script[offset]
        offset += 1
        args = []
        for _ in range(ARITY[op]):
            args.append(offset)
            offset += WIDTH[script[offset]]
        if op in (23,24,25):
            count = struct.unpack_from(">i", script, offset+1)[0]
            offset += 5
            for _ in range(count):
                offset += WIDTH[script[offset]]
        instructions.append((op, script[start:offset], args, start))
    assert offset == 3509 and instructions[4][0] == 26

    start = [call(0, ident(nonce)), b"\x15" + result + integer(2), b"\x1a\x00"]
    # A false gate returns before the very first GotoState. The notification
    # is only sent after vanilla has explicitly armed a disabled trigger again.
    mapped = {i: len(start)+i+(1 if i>=4 else 0) for i in range(len(instructions)+1)}
    for index, (op, data, args, begin) in enumerate(instructions):
        if index == 4:
            start.append(call(2, ident(nonce)))
        if op in (20,21,22):
            target = index + struct.unpack_from(">i", script, args[-1]+1)[0]
            target_offset = mapped[target] - (1 if target == 4 else 0)
            data = data[:args[-1]-begin] + integer(target_offset - mapped[index])
        start.append(data)

    bool_type = strings[b"Bool"]
    int_type = strings[b"Int"]
    none = ident(strings[b"::NoneVar"])
    argument = word(nonce) + word(int_type)
    native = (word(gate) + word(bool_type) + word(strings[b""]) + bytes(4)
              + b"\x02" + word(2) + word(operation) + word(int_type) + argument
              + word(0) + word(0))
    original_header = script[2989:2998]
    run_body = word(run) + original_header + word(1) + argument + script[3000:3030]
    run_body += word(len(start)) + b"".join(start)
    wrapper = (original_header + word(0) + word(1) + word(strings[b"::NoneVar"]) + word(strings[b"None"])
               + word(2) + b"\x17" + ident(run) + self_arg + none + integer(1) + integer(0) + b"\x1a\x00")
    off_run = word(run) + original_header + word(1) + argument + word(0) + word(0)
    rearm = word(2) + call(1, integer(0)) + script[2729:2747]
    new_strings = [GATE, RUN, b"operation", b"stmNonce"]
    edits = [
        (60, 62, word(gate+len(new_strings))),
        (1995, 1995, b"".join(word(len(entry))+entry for entry in new_strings)),
        (2107, 2111, word(2) + script[2109:2111]*2),
        (2593, 2595, word(read_word(2593)+2)),
        (2721, 2723, word(2)),
        (2727, 2747, word(strings[b"::temp9"]) + word(bool_type) + rearm),
        (2989, 3509, wrapper),
        (3653, 3653, native+run_body),
        (3655, 3657, word(read_word(3655)+1)),
        (3771, 3771, off_run),
    ]
    size = struct.unpack_from(">I", script, 2196)[0]
    delta = sum(len(data)-(end-begin) for begin,end,data in edits if begin>2196)
    edits.append((2196, 2200, struct.pack(">I", size+delta)))
    for begin, end, data in sorted(edits, reverse=True):
        script = script[:begin] + data + script[end:]
    return script


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = patch(args.input.read_bytes())
    with args.output.open("xb") as file:
        file.write(result)
    print(hashlib.sha256(result).hexdigest())
