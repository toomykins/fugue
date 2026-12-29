#!/usr/bin/env python3
"""Regenerates the tracker-module test fixture next to this file (tests/audio_module_test.cpp). No dependencies; the
sound is a synthesised sine.

  tone.mod   a 4-channel ProTracker module: one looped 64-byte sine sample, C-2 on row 0, a pattern break on row 15
             (16 rows at speed 6 / tempo 125 = 1.92 s).
"""
import math
import os
import struct

here = os.path.dirname(os.path.abspath(__file__))
sample = bytes((int(100 * math.sin(2 * math.pi * i / 64)) & 0xff) for i in range(64))
header = b'fugue test tone'.ljust(20, b'\0')
samples = struct.pack('>22sHBBHH', b'sine', 32, 0, 64, 0, 32)  # 32 words, volume 64, loop 0..32 words
samples += b'\0' * (30 * 30)
order = bytes([1, 127]) + bytes([0]) * 128
rows = []
for r in range(64):
    cell = [b'\0\0\0\0'] * 4
    if r == 0:
        cell[0] = bytes([0x01, 0xAC, 0x10, 0x00])  # sample 1, period 428 (C-2)
    if r == 15:
        cell[1] = bytes([0x00, 0x00, 0x0D, 0x00])  # Dxx: pattern break
    rows.append(b''.join(cell))
data = header + samples + order + b'M.K.' + b''.join(rows) + sample
with open(os.path.join(here, 'tone.mod'), 'wb') as f:
    f.write(data)
print('tone.mod', len(data))
