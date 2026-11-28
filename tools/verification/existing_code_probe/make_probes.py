#!/usr/bin/env python3
"""Writes the probe plugins used by run.sh into <out>/Data/.

AtlasProbe.esp: a minimal, valid Fallout 4 plugin (validated with LOOT's esplugin) containing
  - WEAP 0x01000800  new record (master index 1 == master count => defined by this plugin)
  - WEAP 0x00012345  override of a Fallout4.esm record (master index 0)
  - CELL 0x01000801  inside a top-level CELL group and a cell-block subgroup
Every record sits inside a GRUP, as in every real plugin; GRUP size includes its 24-byte header.
Flag0x200.esp / Flag0x2.esp: header-only plugins to check light-plugin flag detection.
"""
import os, struct, sys

def sub(t, body): return t + struct.pack('<H', len(body)) + body
def rec(t, fid, body, flags=0): return t + struct.pack('<IIIIHH', len(body), flags, fid, 0, 131, 0) + body
def grup(label, contents, gtype=0): return b'GRUP' + struct.pack('<I4siIHH', 24 + len(contents), label, gtype, 0, 0, 0) + contents
def tes4(flags=0, records=0):
    body = sub(b'HEDR', struct.pack('<fII', 1.0, records, 0x801)) + sub(b'CNAM', b'\0') + sub(b'MAST', b'Fallout4.esm\0') + sub(b'DATA', b'\0' * 8)
    return rec(b'TES4', 0, body, flags)

out = os.path.join(sys.argv[1], "Data")
os.makedirs(out, exist_ok=True)
weap = rec(b'WEAP', 0x01000800, sub(b'EDID', b'AtlasTestRifle\0')) + rec(b'WEAP', 0x00012345, sub(b'EDID', b'OverriddenBaseGameWeapon\0'))
cell = rec(b'CELL', 0x01000801, sub(b'EDID', b'AtlasTestCell\0'))
open(os.path.join(out, "AtlasProbe.esp"), "wb").write(tes4(records=3) + grup(b'WEAP', weap) + grup(b'CELL', grup(struct.pack('<i', 0), cell, 2)))
open(os.path.join(out, "Flag0x200.esp"), "wb").write(tes4(flags=0x200))
open(os.path.join(out, "Flag0x2.esp"), "wb").write(tes4(flags=0x2))
print("probes written to", out)
