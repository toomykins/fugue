#!/usr/bin/env python3
"""Regenerates the MP3 test fixtures next to this file (tests/audio_mp3_test.cpp). Needs `pip install lameenc` (the
encoder is only used to make the files; nothing of it ships). The sound is a synthesised 440 Hz sine.

  tone.mp3        0.5 s, stereo, 44.1 kHz, 128 kbps (MPEG-1 Layer III)
  tone_mono.mp3   0.5 s, mono, 22.05 kHz, 64 kbps (MPEG-2)
  tone_id3.mp3    tone.mp3 behind an ID3v2.3 tag, which a decoder must skip
"""
import math
import os
import struct

import lameenc

here = os.path.dirname(os.path.abspath(__file__))


def encode(rate, channels, kbps, seconds):
    enc = lameenc.Encoder()
    enc.set_bit_rate(kbps)
    enc.set_in_sample_rate(rate)
    enc.set_channels(channels)
    enc.set_quality(2)
    pcm = bytearray()
    for i in range(int(rate * seconds)):
        v = int(0.5 * 32767 * math.sin(2 * math.pi * 440 * i / rate))
        pcm += struct.pack('<h', v) * channels
    return bytes(enc.encode(bytes(pcm)) + enc.flush())


def id3v2(frames):
    body = b''
    for fid, text in frames:
        data = b'\x00' + text.encode('latin-1')
        body += fid + struct.pack('>I', len(data)) + b'\x00\x00' + data
    size = len(body)
    syncsafe = bytes([(size >> 21) & 0x7f, (size >> 14) & 0x7f, (size >> 7) & 0x7f, size & 0x7f])
    return b'ID3\x03\x00\x00' + syncsafe + body


tone = encode(44100, 2, 128, 0.5)
files = {
    'tone.mp3': tone,
    'tone_mono.mp3': encode(22050, 1, 64, 0.5),
    'tone_id3.mp3': id3v2([(b'TIT2', 'Fugue test tone'), (b'TPE1', 'Fugue')]) + tone,
}
for name, data in files.items():
    with open(os.path.join(here, name), 'wb') as f:
        f.write(data)
    print(name, len(data))
