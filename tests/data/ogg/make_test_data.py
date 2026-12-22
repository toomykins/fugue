#!/usr/bin/env python3
"""Regenerates the Ogg Vorbis test fixtures next to this file (tests/audio_stream_test.cpp). Needs `pip install soundfile
numpy` (libsndfile does the encoding; nothing of it ships). The sounds are synthesised sines.

  tone_stereo.ogg   1.0 s, 440 Hz, stereo, 44.1 kHz; the right channel is half as loud
  tone_mono.ogg     1.0 s, 330 Hz, mono, 22.05 kHz (a rate the mixer must resample)
"""
import os

import numpy as np
import soundfile as sf

here = os.path.dirname(os.path.abspath(__file__))


def write(name, data, rate):
    channels = 1 if data.ndim == 1 else data.shape[1]
    path = os.path.join(here, name)
    with sf.SoundFile(path, 'w', samplerate=rate, channels=channels, format='OGG', subtype='VORBIS') as f:
        f.write(data.astype(np.float32))
    print(name, os.path.getsize(path))


t = np.arange(44100) / 44100
sig = 0.5 * np.sin(2 * np.pi * 440 * t)
write('tone_stereo.ogg', np.stack([sig, 0.5 * sig], axis=1), 44100)
t = np.arange(22050) / 22050
write('tone_mono.ogg', 0.5 * np.sin(2 * np.pi * 330 * t), 22050)
