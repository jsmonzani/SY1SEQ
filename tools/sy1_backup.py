#!/usr/bin/env python3
"""Back up Synth1 / SY1 patches from an FM-1 running SY1, over USB MIDI.

  tools/sy1_backup.py [--packs] [--port NAME] OUTPUT_DIR

Reads patches from the FM-1's 256-slot user bank using SysEx command 0x07
and writes them as standard .sy1 files numbered sequentially from 0001.sy1.
With --packs, only backs up non-empty patches from the last 16 slots (241..256).
Needs mido with python-rtmidi.
"""
import argparse
import struct
import sys
import time
from pathlib import Path

import mido

HEAD = [0x7D, 0x53, 0x59, 0x31]  # after F0: non-commercial ID, "SY1"
SLOTS = 256
PACK_SLOTS = 16
PAYLOAD_LEN = 226
NPARAMS = 99


def find_port(names, want):
    tests = [lambda n: want.lower() in n.lower()] if want else [lambda n: "SY1" in n, lambda n: "FM-1" in n]
    for t in tests:
        for n in names:
            if t(n):
                return n
    return None


def ask(out, inp, data, answer, timeout, match_prefix=None):
    """Send a SysEx frame (between F0 and F7) and wait for its reply."""
    for _ in range(3):
        for _ in inp.iter_pending():
            pass
        out.send(mido.Message("sysex", data=data))
        end = time.time() + timeout
        while time.time() < end:
            for m in inp.iter_pending():
                if m.type == "sysex" and list(m.data[:4]) == HEAD and len(m.data) > 4 and m.data[4] == answer:
                    payload = list(m.data[5:])
                    if match_prefix is None or payload[:len(match_prefix)] == match_prefix:
                        return payload
            time.sleep(0.005)
    return None


def unpack_7bit(packed: list[int], expected_len: int) -> bytes:
    """Unpack 7-bit SysEx groups (1 top-bits byte + up to 7 low-7-bit bytes) into 8-bit bytes."""
    out = bytearray()
    i = 0
    while i < len(packed) and len(out) < expected_len:
        top = packed[i]
        i += 1
        for bit in range(7):
            if i >= len(packed) or len(out) >= expected_len:
                break
            b = (packed[i] & 0x7F) | (((top >> bit) & 1) << 7)
            out.append(b)
            i += 1
    return bytes(out)


def read_slot_record(out, inp, slot: int) -> bytes | None:
    """Read a 226-byte patch record from a 0-indexed slot via command 0x07 (parts 0 and 1)."""
    lo7 = slot & 0x7F
    hi7 = (slot >> 7) & 0x7F

    # Part 0: bytes 0..118 (119 bytes)
    r0 = ask(out, inp, HEAD + [0x07, lo7, hi7, 0], 0x47, 2.0, match_prefix=[lo7, hi7, 0])
    if not r0 or len(r0) < 4:
        raise RuntimeError(f"Timeout or invalid response reading slot {slot + 1} (part 0).")
    if r0[3] != 1:  # 0 = empty slot
        return None
    part0 = unpack_7bit(r0[4:], 119)
    if len(part0) != 119:
        raise RuntimeError(f"Incomplete part 0 for slot {slot + 1}: got {len(part0)} bytes.")

    # Part 1: bytes 119..225 (107 bytes)
    r1 = ask(out, inp, HEAD + [0x07, lo7, hi7, 1], 0x47, 2.0, match_prefix=[lo7, hi7, 1])
    if not r1 or len(r1) < 4 or r1[3] != 1:
        raise RuntimeError(f"Timeout or invalid response reading slot {slot + 1} (part 1).")
    part1 = unpack_7bit(r1[4:], 107)
    if len(part1) != 107:
        raise RuntimeError(f"Incomplete part 1 for slot {slot + 1}: got {len(part1)} bytes.")

    record = part0 + part1
    if len(record) != PAYLOAD_LEN or record[0] != 0xA5:
        return None
    return record


def record_to_sy1(record: bytes) -> tuple[str, str]:
    """Convert a 226-byte binary user patch record into .sy1 text content."""
    raw_name = record[4:28].split(b"\x00", 1)[0]
    name = raw_name.decode("latin-1", errors="replace").strip()
    if not name:
        name = "Untitled"

    values = struct.unpack("<99h", record[28:28 + NPARAMS * 2])

    lines = [name, "ver=113"]
    for idx, val in enumerate(values):
        lines.append(f"{idx},{val}")

    return name, "\r\n".join(lines) + "\r\n"


def main():
    ap = argparse.ArgumentParser(description="Back up Synth1 patches from an FM-1 running SY1")
    ap.add_argument("output_dir", type=Path, help="destination directory for .sy1 files")
    ap.add_argument("--packs", action="store_true", help="only back up non-empty patches from the last 16 slots (241..256)")
    ap.add_argument("--port", help="the FM-1's MIDI port (part of its name; default: the one named SY1)")
    a = ap.parse_args()

    name_in = find_port(mido.get_input_names(), a.port)
    name_out = find_port(mido.get_output_names(), a.port)
    if not name_in or not name_out:
        sys.exit("No FM-1 running SY1 found on USB. Ports: " + ", ".join(mido.get_output_names()))

    with mido.open_input(name_in) as inp, mido.open_output(name_out) as out:
        r = ask(out, inp, HEAD + [0x03], 0x43, 3.0)
        if not r:
            sys.exit(f"{name_out} does not answer as SY1.")
        if len(r) < 5 or (r[4] & 0x01) == 0:
            sys.exit("Firmware on FM-1 does not support SysEx command 0x07 (requires 0.3.2+).")

        a.output_dir.mkdir(parents=True, exist_ok=True)

        slot_range = range(SLOTS - PACK_SLOTS, SLOTS) if a.packs else range(SLOTS)
        saved = 0

        for slot in slot_range:
            record = read_slot_record(out, inp, slot)
            if record is None:
                continue
            saved += 1
            name, sy1_text = record_to_sy1(record)
            out_file = a.output_dir / f"{saved:04d}.sy1"
            out_file.write_bytes(sy1_text.encode("latin-1", errors="replace"))
            print(f"{saved:04d}.sy1  (slot {slot + 1:03d})  {name}")

        scope = f"last {PACK_SLOTS} slots" if a.packs else f"{SLOTS} slots"
        print(f"{saved} patches backed up from {scope} to {a.output_dir}.")


if __name__ == "__main__":
    main()