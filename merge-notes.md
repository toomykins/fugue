# Merge notes: upstream v0.6.0 into Android port

Merge inputs: port `37dda6e` (alpha8) and `upstream/main` `811e419` (`v0.6.0`).
No conflict resolution changed the Android launcher identity or JNI package namespace.

## Upstream-owned files

Rule: take upstream's reviewed/current implementation, especially the versions that include
merged PRs #42 and #44 or the upstream fixes for open #40, #41 and #43. The Android sink
and JNI integration live in non-conflicting Android-specific files and remain in the tree.

| File | Resolution | Android delta |
| --- | --- | --- |
| `audio/clip.h` | Upstream implementation | Re-applied the Android 8 MiB stream threshold (`__ANDROID__`); desktop remains 24 MiB. |
| `audio/decode.cpp` | Upstream implementation | None needed; decoder API is shared. |
| `audio/midi.cpp` | Upstream implementation | None in this conflict; Android MIDI glue and platform provider remain in their separate files. |
| `audio/mixer.cpp` | Upstream implementation | None needed. |
| `audio/mixer.h` | Upstream implementation | None needed. |
| `audio/mp3.cpp` | Upstream implementation | None needed. |
| `audio/pcmstream.h` | Upstream implementation | None needed. |
| `audio/player.cpp` | Upstream implementation | Generic `openSink()` remains; Android dispatch is preserved in `audio/sink.cpp` and `audio/androidsink.cpp`. |
| `audio/player.h` | Aligned to upstream because upstream's `player.cpp` requires its cache layout | Re-applied only the Android 48 kHz output rate guard. |
| `net/respump.cpp` | Upstream implementation, including upstream retry/re-request behavior | None re-applied; Android resource handling uses the shared pump. |
| `net/respump.h` | Upstream interface and counters | The Android map diagnostics now consume only counters exposed by upstream; pump-only wire-state fields were not restored. |
| `shell/entitymap.cpp` | Upstream implementation for plane-master admission | None re-applied; the port's Android JNI/UI code is outside this file. |
| `shell/planeeffects.cpp` | Upstream implementation for plane-master handling | None re-applied. |
| `shell/spriterenderer.cpp` | Upstream implementation for failed-sprite skipping | None re-applied. |
| `shell/gamepadmap.h` | Upstream implementation from #44 | Android's native controller adapter remains in `app/androidgamepad.*`. |
| `shell/tests/gamepadmap_test.cpp` | Upstream test | Android adapter tests remain in the port's other test files. |
| `tests/audio_module_test.cpp` | Upstream test | None needed. |
| `tests/audio_mp3_test.cpp` | Upstream test | None needed. |
| `tests/audio_stream_test.cpp` | Upstream test | None needed. |
| `tests/data/module/make_test_data.py` | Upstream fixture generator | None needed. |
| `tests/data/mp3/make_test_data.py` | Upstream fixture generator | None needed. |
| `tests/data/mp3/tone.mp3` | Upstream binary fixture | None; upstream bytes selected. |
| `tests/data/mp3/tone_id3.mp3` | Upstream binary fixture | None; upstream bytes selected. |
| `tests/data/ogg/make_test_data.py` | Upstream fixture generator | None needed. |
| `tests/rscstore_test.cpp` | Upstream test | None re-applied; upstream resource re-request behavior is authoritative. |

## Combined files

Rule: preserve upstream structure/behavior and the Android-port blocks, without restoring the
older copies of upstream-owned logic.

| File | Resolution | Android delta retained |
| --- | --- | --- |
| `CMakeLists.txt` | Kept port HTML-backend selection and upstream SDL3 setup. SDL3 discovery is available to shell/tests while Android WebView and `none` backends remain supported. | Android `androidwebview`/`none` Qt requirements and port test gating. |
| `THIRD-PARTY-NOTICES.md` | Kept upstream dr_mp3 and SDL3 notices and the Android libopenmpt overlay details. | Removed the obsolete TinySoundFont/FluidR3 notices after taking upstream's soundfont-free MIDI synth. |
| `app/main.cpp` | Kept Android lifecycle diagnostics and upstream SDL gamepad startup in independent guards. | `Q_OS_ANDROID` checkpoints and Android gamepad shutdown retained. |
| `app/androidstart.cpp` | Kept the Android start screen; routed its editable fields and read-only log view through the shared paste wiring expected by the source-scan test. | Android start-screen behavior retained. |
| `shell/CMakeLists.txt` | Kept backend source selection plus upstream SDL3 linkage and tests. Removed the duplicate registration of the same gamepad-map suite. | Android WebView source/header selection and Android-only test registrations retained. |
| `shell/focusfilter.h` | Combined the shared held-key contract. | Android gamepad directions remain supported. |
| `shell/mapwidget.cpp` | Kept upstream's ordinary mouse-event synthetic click route and already-held-button guard; retained per-notch wheel dispatch. | Touch and Android input paths remain in the port's surrounding implementation. |
| `shell/mapwidget.h` | Kept upstream `presentedCenter()` and the port's synthetic pointer APIs. | Android gamepad use of click/wheel helpers retained. |
| `shell/skinwindow.cpp` | Kept upstream rendering/input behavior; center the shared native status toolbar within its pane and only host INFO selectors that have tabs to select. | No-tab INFO layouts retain the menu status toggle. |
| `shell/tests/compact_test.cpp` | Kept the compact status-toggle test aligned with the no-tab INFO behavior. | Verifies the native panel toggle when a status tab selector is present. |
| `shell/tests/logredact_test.cpp`, `shell/tests/exitinfo_test.cpp` | Replaced real-looking account identifiers in redaction fixtures with synthetic examples. | Redaction coverage is unchanged. |
| `shell/tests/composition_test.cpp` | Took upstream's broader all-flag plane-master test, superseding the narrower port assertion that treated another flag as unsupported. | No Android-only behavior in the test. |
| `shell/tests/entitymap_test.cpp` | Took upstream's broader plane-master and animated-master coverage. | No Android-only behavior in the test. |
| `tests/winicon_test.cpp` | Kept equivalent assertion with upstream formatting. | None needed. |
| `shell/tests/compositiongpu_test.cpp` | Kept upstream's single, expanded failed-sprite test (including failure counters); removed the port's duplicate function with the same QtTest slot name. | None needed. |

Port-only audio test suites `tests/audio_cache_test.cpp`, `tests/audio_loop_test.cpp`, and
`tests/audio_midi_test.cpp` were removed because upstream has no versions of them and they
exercise the port's non-Android cache/loop/MIDI-worker changes, which are not retained under
this policy. `tests/audio_gate_test.cpp` remains as coverage for the Android audio-focus gate.
The Android audio-focus JNI bridge remains in `app/androidaudio.cpp`; its old TinySoundFont
provider was removed because upstream's MIDI stream synthesizes without an external soundfont.

The Android AAudio implementation and dispatch remain in `audio/androidsink.cpp`,
`audio/sink.cpp`, `audio/sink.h`, `audio/CMakeLists.txt`, and the Android audio-focus bridge.
They did not conflict; `audio/player.cpp` continues to open the platform sink through the shared
`openSink()` interface.
