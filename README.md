# Deluge Community Firmware — Custom Optimized Fork (`1.1.x`)

> [!WARNING]
> **Experimental / Unofficial Build — Use at Your Own Risk**
>
> This is a personal, unofficial fork of the [Synthstrom Audible Deluge Community Firmware](https://github.com/SynthstromAudible/DelugeFirmware) based on **v1.1.1**.
> **Stability, reliability, and backward compatibility are NOT guaranteed.** Always back up your SD card (songs, presets, samples) before flashing or testing any build from this repository. For the officially maintained firmware, please visit https://synthstromaudible.github.io/DelugeFirmware/.

## Overview

This fork stays on the lightweight **v1.1.1** feature base while focusing on three areas:

* **Performance & Hardware Optimization**: Enables the Renesas RZ/A1L 128 KB PL310 L2 cache (with L1+L2 DMA cache maintenance), bit-exact / aurally identical ARM/NEON vectorization and register-caching across core DSP paths (LP/HP Ladder & SVF filters, parallel filter routing, EQ, Phaser/Chorus/Flanger, Freeverb & reverb send, RMS compressor, time-stretcher, wavefolder/clipping distortion, bitcrushing/SRR, audio mixing, and NE10 FFT), faster SD/XML/PIC/encoder/UI routines, reclaimed internal SRAM, and single-partition LTO + loop compiler optimizations (`-flto-partition=none`, `-fdevirtualize-at-ltrans`, `-fsplit-loops`, `-funswitch-loops`). In real-hardware voice-stress benchmarks, this delivers roughly **+20–25% higher sustained/peak polyphony** compared to official v1.1.1 with identical sound output.
* **Safety & Bugfix Backports**: Real-time and memory safety fixes (VFP/NEON register preservation in IRQs, DMA/cache/driver concurrency fixes, allocator hardening) plus selected DSP, storage, and USB/MIDI bugfixes backported from upstream Community Firmware 1.2.x / 1.3.x.
* **Targeted Ergonomics, Workflow & OLED Improvements**: Streamlined playback start behavior, richer at-a-glance status information on OLED units, and a curated selection of Community Firmware v1.2.0 / v1.3.0 workflow features backported without impacting DSP performance (detailed below).

Prebuilt `.bin` binaries are published on the [Releases](https://github.com/OuinOuin74/DelugeFirmware/releases) page.

---

## Ergonomics & Key Combination Changes

| Shortcut | Context | Behavior |
| :--- | :--- | :--- |
| **`Play`** | Stopped in a Clip, Arranger, or other timeline view | Starts playback from the **current horizontal pad scroll position** (no need to hold `◄►` + `Play`). In Song / Performance views (no timeline scroll), starts normally. |
| **`Shift` + `Play`** | Stopped in any timeline view | Forces playback to start from the **beginning (position 0)**. |
| **`Shift` + `Play`** | **While playing** | **Panic / Kill Switch**: stops playback and **immediately silences all sound** — cuts all active voices (synths, kits, audio tracks) and clears all Delay, ModFX (Chorus / Flanger / Phaser / GrainFX), Stutter, Compressor, and global Reverb buffers. *(Pressing `Play` alone still stops normally and lets FX tails decay naturally.)* |
| **`◄►` (Horizontal encoder press) + `Play`** | Stopped | Still starts from the current scroll position (preserved for compatibility). |
| **`Shift` + click gold encoder** | Song, Arranger, Performance, Clip (Synth / Kit Row / Kit Global FX / Audio / MIDI), Keyboard, Sound Editor, Automation View | **Smart reset to default**: if the parameter is automated, deletes its automation (existing behavior); if not automated, **resets the parameter to its default value** (undoable, updates LEDs/popup/MIDI follow; also resets Master Compressor Threshold / Ratio / Attack / Release / Sidechain HPF when editing the compressor). *(New in `1.1.16`)* |
| **Hold top row pads `x = 12..15` (`y = 7`)** | `Settings > Firmware Version` | Displays a persistent live-updating diagnostic popup while held (4 Hz change-only refresh, negligible CPU cost): `x = 12` battery/system voltage (`mV`), `x = 13` PIC firmware version, `x = 14` active voices, `x = 15` live free internal RAM (`KB`). Closes automatically on release. *(Enhanced in `1.1.15`)* |
| **Hold `Record` + turn `Select`** | Any view | View and change the global **Threshold Recording** mode (`DISABLED` / `LOW` / `MEDIUM` / `HIGH`), saved to Flash ROM on release. Also accessible under `SETTINGS > RECORDING > THRESHOLD RECORDING (THRE) > MODE`. *(v1.3.0 backport)* |
| **`Tap Tempo`** | Any view | Requires **4 consecutive presses** to engage tap tempo (preventing accidental tempo changes; always active without an extra menu toggle). *(v1.3.0 backport)* |
| **Hold empty pad + turn `Select`** | Song Grid View | Select the **new clip type** (`Synth`, `Kit`, `MIDI`, `CV`, `Audio`) before releasing the pad instead of immediately creating a Synth clip. Default type & "use last clip type" are configurable under `SETTINGS > DEFAULTS > UI > CLIP TYPE`. *(v1.2.0 backport)* |
| **`Keyboard`** | Song Grid View | Enters **Performance View** directly (consistent with Song Row View and Arranger View). Pink Grid Mode has been removed. *(v1.2.0 backport)* |
| **`Shift` + `Name` pad (`x = 11, y = 5`)** | Clip View (Synth / MIDI / CV, or Kit with `Affect Entire` on) | **Rename the current clip**. Copying a named clip automatically preserves and increments a unique numeric suffix on the target track (e.g. `BRIDGE` → `BRIDGE2` → `BRIDGE3`). *(Without `Affect Entire` in a Kit, still renames the selected drum row.)* *(v1.2.0 / v1.3.0 backport)* |
| **Hold Audition pad + `Velocity` pad (`x = 15, y = 1`)** | Instrument Clip View / Automation View | Enters **Velocity View** to program, insert, and remove note velocities per note row (with fine-tuning via `◄►`, pad selection ramps, quantize, and auditioning). Press **`Affect Entire`** inside Velocity View to toggle **Folded Velocity View** (`ALL NOTES` / `ALL DRUMS`), editing all note rows simultaneously with relative velocity scaling, colour-coded bands, middle-value presses, and multi-column ramps. *(Enhanced in `1.1.18`)* |
| **Hold Track clip pad + turn `◄►` (Horizontal)** / **Hold Section pad + turn `▲▼` (Vertical)** | Song Grid View | **Reorder tracks horizontally** or **reorder sections vertically** in Grid View (preserving clip groupings, colours, and undo history). *(New in `1.1.18`)* |
| **Press `Select`** | Slicer (Region mode on samples with loop markers) | Prompts **`Loop only`** vs **`Whole file`** so you can slice strictly within the sample's loop region or across the full file. *(New in `1.1.18`)* |
| **Press `Select`** | Toggle (`ON`/`OFF`) menu items | Toggles the setting **directly without entering the submenu** (rendered as a checkbox on OLED and the last dot on 7-seg). *(v1.2.0 backport)* |
| **Long-press `Scale`** | Clip / Keyboard / Automation View (in Scale Mode) | Displays the current **root note and scale name** without exiting Scale Mode (vertical encoder click scale popup removed). *(v1.2.0 backport)* |
| **Hold `Affect Entire` + edit parameter** | Kit Sound Editor (`Affect Entire` LED flashes) | Batch-edits **all Sound parameters** across every `SoundDrum` row in the Kit (except Oscillator Type and patch cable strengths). *(v1.3.0 backport)* |
| **`Learn` + `◄►` (Horizontal encoder press)** / **`Shift` + `Learn` + `◄►`** | Automation View (Automation Editor) | **Copy / Paste** automation for the current parameter (matching the Instrument Clip View note copy/paste shortcut; also supports CV clips). *(v1.3.0 backport)* |
| **Hold another row's Audition pad + waveform shortcut** | Sample Marker Editor (Kit) | Swaps the waveform editor **in place** to that drum row without exiting and re-entering (holding the current row still grabs markers normally). *(New in `1.1.21`, `#5483`)* |
| **Press & turn `▲▼` (Vertical encoder)** / **`Shift` + `▲▼`** | Instrument Clip View | Displays an OLED popup showing the vertical transposition (`++OCTAVE`, `--SEMITONE`, `++INTERVAL`) and the visible note range (`G3:D4`). *(New in `1.1.21`, `#5461`)* |
| **Tap vs Hold clip pad (Green Launch Mode)** | Song Grid View (*Select in green mode*) | A short tap toggles clip arm/mute **without changing the selected clip**; holding past `kShortPressTime` or turning an encoder/performing an action selects it. *(New in `1.1.21`, `#5455`)* |
| **Horizontal zoom out (`◄►` press + turn)** | Clip View | **Maximum zoom out** is no longer limited to the clip length. *(v1.2.0 backport)* |
| **`Save`** | Already-saved Song | Opens `Save song` directly on the **current song file** instead of auto-incrementing. Pressing `Select`/`Save` opens **`Overwrite?`** with **`OK`** (default, overwrites current song), **`New version`** (pre-fills the next incremented name ready to rename or save), and **`Back`** (cancels without touching any file). *(New in `1.1.23`)* |

---

## OLED Display, Recording & UI Changes

*(Visual OLED changes below apply to OLED-equipped Deluge units; Threshold Recording, Master Transpose cents, Kit Affect Entire batch editing, Automation copy/paste, 4-press Tap Tempo, toggle dot, Velocity View, clip creation, Performance shortcut, and Arranger optimization also benefit 7-Segment units.)*

### 1. Song & Arranger View Layout
Backported from Community Firmware v1.3.0:
* **Top-right**: Metronome icon + **live BPM** (updates dynamically whenever tempo changes).
* **Center**: Current **song name** (or `UNSAVED`), with automatic horizontal scrolling for long titles.
* **Bottom-left**: Current **root note and scale** name.

### 2. Clip Name & Section / `Unique` Indicator
On the 3rd line of the OLED wherever a clip is shown:
* **Named session clips**: displays the section number prefix followed by the custom name (e.g. **`3: CHORUS`**), scrolling automatically when long.
* **Unnamed session clips**: displays **`Section N`** (1-based).
* **Arrangement-only clips**: displays the clip's custom name if set, or **`Unique`** otherwise.
* **Cloning named clips**: copying a named clip in Song Row or Grid View preserves its name and automatically adds/increments a numeric suffix until unique on the target track (e.g. `BRIDGE` → `BRIDGE2` → `BRIDGE3`).
* Visible in **Song View** (while holding a clip pad), **Arranger View** (while holding a clip instance or turning `Select`), and continuously inside **Clip Views & Keyboard View** (`Synth`, `Kit`, `Audio`, `MIDI`, `CV`).

### 3. Battery Icon & Percentage Indicator (Top-Left)
Positioned in the **top-left corner**, symmetrical to the metronome + BPM on the top-right:
* **On battery**: Displays a dynamic **10×7 battery icon** (0–5 charge bars) + estimated percentage (**`0%`–`100%`**), mapped from the internal ADC (`SYS_VOLT_SENSE`) via a piecewise-linear 18650 Li-ion discharge curve aligned with the Deluge's hardware low-battery LED thresholds (`3200 mV` solid red ≈ `10%`, `2900 mV` blinking ≈ `3%`), with `20 mV` hysteresis to prevent flicker.
* **On external power (USB / 9–12 V DC)**: When system voltage rises above `4300 mV` (exits below `4230 mV`), displays a **charging lightning-bolt icon + `CHG`** instead of an inaccurate percentage.
* **Smart non-overlapping placement across views**:
  * **Icon + text**: Song View, Arranger View, Performance View (normal mode), and Clip / Keyboard views for `Synth`, `Kit`, `MPE zone`, and `Internal`.
  * **Compact text only** (automatic fallback): Clip views with narrower top margins (`Audio track`, `MIDI channel`).
  * **Automatically hidden**: `CV / gate channel`, Performance edit mode, Settings menus, file/preset browsers, Automation view, Sample Marker editor, rename dialogs, context menus, Slicer, and popups — never overlaps existing text.
* *Hardware note*: Because the Deluge measures system rail voltage rather than using a dedicated coulomb-counting fuel gauge, the percentage is an approximation (roughly ±5–10% depending on cell wear and load such as LED brightness or internal speaker), and true cell percentage cannot be read while externally powered.

### 4. Selected Community Firmware v1.2.0 / v1.3.0+ UI Polish, Performance, Safety & Sound Enhancements
* **In-Place Song Saving with `New version` Option (`1.1.23`)**:
  * Pressing `Save` on an already-saved song now opens `Save song` directly on the **current song filename** instead of automatically creating an incremented copy (new unsaved songs still default to the next free `SONG` slot; Synth/Kit presets are unchanged).
  * Confirming on an existing song opens the **`Overwrite?`** popup with **`OK`** (`OVERWRITE` on 7-seg) selected by default (1 click of `Select`/`Save` overwrites the current song), **`New version`** (`NEW` on 7-seg, 1 turn of `Select`) to pre-fill the next incremented filename (`MYSONG 2`, `SONG005A`, etc.) ready to rename or save, and **`Back`** to cancel without touching any file.
* **Deep UI, Menu & Undo/Redo Hardening Audit (`1.1.22`)**: Fixes 21 verified crash, memory-corruption, out-of-bounds, and stuck-mode bugs discovered across the UI, menus, and undo/redo engine (zero Song XML changes):
  * **Performance View & Keyboard Safety**: Fixes an out-of-bounds write (`fxPress[255]`) when releasing stutter on view exit or after mod-encoder stutter (`releaseViewOnExit()` / `releaseStutter()`), bounds-checks `normalPadAction()` shortcut lookup, and prevents negative `scrollOffset` / 196 KB out-of-bounds `noteColours[]` reads in `KeyboardLayoutInKey` at high `Row step` values.
  * **Arranger Automation & Null-Clip Hardening**: Fixes the `1.1.21` Arranger Automation View pad-press null dereference (`handleAutomationSinglePadPress` / `handleAutomationMultiPadPress`), guards `performActualRender()`, `renderDisplay()`, `getLastSelectedParamArrayPosition()`, `SoundEditor` (`setLedStates`, `modEncoderAction`, `markInstrumentAsEdited`, `SAVE`), and Grid Green clip-type changes when `currentClip == nullptr`, and fixes an uninitialized `isAutomated` pointer on OLED Automation Editor.
  * **Shared Menu Type-Safety**: Adds `ModControllableAudio::isSound()` so shared menus (`sample::Interpolation`, `FilterRouting`, `filter::LPFMode`, `filter::HPFMode`) no longer cast `GlobalEffectable*` (Song, Kit Global FX, AudioClip) to `Sound*` and read out-of-bounds fields.
  * **Live Song-Load & `BACK` Long-Press Safety**: Restores the nullified UI stack and frees `preLoadedSong` on song-load failures during live playback (preventing `uiNavigationHierarchy[-1]` crashes on OLED and `getRootUI() == nullptr` lockups on 7-seg), guards `closeUI()` / `renderUIsForOled()` against empty stacks, and gates `TimerName::BACK_MENU_EXIT` on `!sdRoutineLock && getRootUI() && currentUIMode == UI_MODE_NONE` to eliminate OOB crashes and stuck-mode softlocks.
  * **Undo/Redo & View Transitions**: Records `getRootUI()` instead of `getCurrentUI()` in `ActionLogger::getNewAction()` (preventing `SoundEditor` from being placed on `uiNavigationHierarchy[0]` as a `RootUI`), adds proper `performanceSessionView` undo/redo transitions, resets `automationView.onArrangerView` across all exit/undo/song-load/menu paths, and guards null `currentClip` on clip-minder undo transitions.
  * **Arranger, Session Grid, Kit, Slicer & Browser Fixes**: Fixes vertical ClipInstance drag null dereferences (`moveClipToSession`, `editPadAction`, `verticalScrollOneSquare`, `View::setModLedStates`) and `lastInteractedClipInstance` use-after-free, blocks deleting the final real session clip while a pending overdub exists (preventing 0-clip crashes), fixes Kit MIDI Learn null dereference on empty rows, bounds-checks `auditionPadIsPressed[]` in filtered `copyNotes()`, fixes manual `Slicer` `BACK` crash on new Kits, resets `Browser::fileIndexSelected` in `emptyFileItems()`, fixes Velocity View ramp division-by-zero on note tails, clears held/folded pad presses on Automation/Velocity/Kit-delete/Grid-Blue transitions, settles Grid Blue section moves before clip presses, and fixes the `xZoom`/`xScroll` typo after auto-extending linear recording.
* **December 2026 Upstream Stability Backports & Workflow Polish (`1.1.21`)**:
  * **Kit Sound Menu `E411` Crash Fix (`#5464`)**: Centralizes Kit Global FX vs Drum targeting in `SoundEditor::setup()` via `KitTarget`, preventing `E411` freezes after toggling `Affect Entire` off and ensuring new drum creation / audition shortcuts always target the drum.
  * **Grid View Save-During-Zoom Use-After-Free Fix (`#5471`)**: Resets held grid pad presses when starting the clip-entry zoom animation so pressing `Save` mid-zoom cannot delete the clip being entered.
  * **Arranger Fuzzer & Automation View Crash Fixes (`#5465`, `#5470`, `#5484`, `#5485`, `#5480`)**: Moves clip instances in reverse order when inserting time (`Shift` + `◄►`) so undo/redo binary searches stay ordered (`E410`/`E280`/`E245`), clamps recorded `xScrollArranger` to `≥ 0`, makes Arranger Automation View safe when `currentClip == nullptr` with proper Arranger ↔ Automation undo/redo transitions, prevents `E441` wraparound when pasting Song automation at `t = 0`, fixes `E433` param-lock corruption on notes of longer `NoteRow`s, and guards null `Sound*` in `osc::AudioRecorder::isRelevant()`.
  * **Automation View Pad Selection & LED Fixes (`#5459`)**: Ignores pads past clip end, preserves two-pad selections through automation shifts and no-op horizontal turns, refreshes display & knob indicators after undo/redo or collapsing a two-pad selection, protects Song automation nodes past `effectiveLength` on horizontal shift, and eliminates an unaligned 4-byte RGB pixel read in `PadLEDs::renderZoomedSquare()`.
  * **Workflow Polish (`#5483`, `#5461`, `#5455`)**: In-place Kit row switching in `SampleMarkerEditor` (hold another row's audition pad + waveform shortcut), OLED popup with visible note range on vertical note transposition, and tap-to-mute vs hold-to-select refinement in Grid green mode (*Select in green mode*).
* **Selectable `HQ` Enhanced WSOLA Time-Stretcher & Bit-Exact Native Optimization (`1.1.20`)**:
  * **Setting (`SETTINGS > DEFAULTS > TIME STRETCH` / `STRC`)**: Choose between **`Classic`** (`CLAS`, default) and **`HQ`** (`HQ`), persisted in Flash ROM (zero Song XML changes — 100% v1.1.1 Song XML compatible). `SampleCache` entries are automatically keyed by mode so switching takes effect cleanly without stale caches.
  * **`Classic` (Default — Bit-Exact Optimized)**: Preserves the **100% identical sonic signature** of the original Deluge time-stretcher while register-hoisting and branch-hoisting the hot loops in `Sample::fillPercCache()`, `Sample::getAveragesForCrossfade()`, and `TimeStretcher::hopEnd()`.
  * **`HQ` (Enhanced Time-Domain WSOLA — Low CPU, 0 ms Latency, Full Polyphony)**: Replaces the removed experimental FFT vocoder with a lightweight NEON-accelerated time-domain WSOLA engine designed for the 400 MHz Cortex-A9:
    * **NEON 2-Stage Coarse-to-Fine Joint Stereo NCC Phase Alignment**: Replaces the 3-bucket L+R moving-average phase search (and its premature 4-zero-crossing cutoff) with overflow-proof NEON 256-tap joint stereo normalized cross-correlation down to 43 Hz (±512 samples) + parabolic sub-sample alignment, preventing phase cancellation and preserving wide stereo images.
    * **Correlation-Adaptive Raised-Cosine (Hann) Crossfade**: Replaces hard linear crossfades with smooth raised-cosine envelopes dynamically normalized by the measured splice correlation `r` (sum-to-1 on phase-locked tonal material, constant-power on uncorrelated pads/reverb to eliminate mid-crossfade volume dips).
    * **Broadband Directional Onset Avoidance & Musically-Tuned Hop Tables**: Scans splice boundaries directly for positive broadband + high-frequency attacks (avoiding double-triggers on kicks, snares, and plucks without allocating `percCache` clusters), paired with tighter grain lengths (no 250 ms echo) and smooth crossfade proportions.
* **Post-1.3.0 Performance & RAM Optimizations (`1.1.18` — Lot 2)**:
  * **NEON Stereo Unison Panning (`#5375`)**: Vectorized ARM NEON stereo/mono panning (`stereo_pan.h`), cached unison stereo amplitudes on `Sound`, and trimmed voice buffer `memset`.
  * **Contiguous `ParamManager` Allocation (`#5364`)**: Allocates `UnpatchedParamSet + PatchedParamSet + PatchCableSet` in a single contiguous block to reduce heap fragmentation and overhead.
  * **NoteRow Memory Compaction (`#5467`)**: Shrinks oversized `InstrumentClip::noteRows` allocations after song load and packs `NoteRow` fields tighter.
  * **Deferred Automation LED/UI Timer (`#5362`)**: Replaces per-tick `notifyParamAutomationOccurred` timer overhead with an inline bitmask flushed from `UITimerManager::routine()`.
  * **Silent Kit & AudioClip FX Render Skipping (`#5247`)**: Skips idle FX chains on silent Kits and AudioClips once delay/ModFX/stutter tails finish (while keeping live recording and direct-to-song fast paths intact).
  * **SD Sample Folder Index (`#5353`)**: Stealable in-RAM directory index accelerates loading Songs/Kits with many samples in the same folder without repeated FAT directory walks; automatically invalidates on SD card swap.
* **Post-1.3.0 XML-Safe Workflow Improvements (`1.1.18` — Lot 3)**:
  * **Folded Velocity View (`Affect Entire`, `#5365`)**: Press `Affect Entire` inside Velocity View (`ALL NOTES` / `ALL DRUMS`) to view and edit all note rows together with colour-coded velocity bands, relative velocity scaling, two-finger middle-value presses, multi-column ramps, and horizontal encoder fine-tuning.
  * **Song Grid View Track & Section Reordering (`#5314`, `#5331`)**: Hold a clip pad + turn `◄►` to move a track horizontally, or hold a section pad + turn `▲▼` to reorder sections vertically (with undo support; section colour is only written to XML when customized so untouched songs emit identical v1.1.1 XML).
  * **Live OLED Threshold Recording Level Meter (`#5229`)**: Displays real-time stereo L/R input VU bars, blinking threshold level line (while waiting), dotted caution line with `!` clip warning, and blinking `REC` indicator during Audio Recorder capture.
  * **Slicer "Loop Only" / "Whole File" (`#5401`)**: In Slicer region mode on samples with loop points, prompts to slice only the loop region or the whole file.
  * **Clean MIDI Sustain Pedal CC64 (`#5457`)**: Properly holds active Synth voices while CC64 ≥ 64 and releases deferred note-offs cleanly on pedal up (or `ALL_NOTES_OFF`).
* **Post-1.3.0 Stability, UBSan & Memory-Safety Hardening (`1.1.17`)**: Comprehensive "Rock Solid" backport across 69 files from upstream post-v1.3.0 Community Firmware (including Mythos Rounds 1 & 2 memory-safety audits `#5376`/`#5377`/`#5384`/`#5385`, UBSan fixes `#5429`, and 16 targeted bugfixes): stops all DMA channels before chainload, guards `TimeStretcher` coarse tables & hop clusters, hardens WAV/AIFF/Wavetable 64-bit bounds, prevents freeing actively recorded samples or partially loaded songs, fixes RingMod + Osc Sync buffer write order, hardens `MemoryRegion`/`ResizeableArray`/`String`/`SampleCluster`/`Browser`/`Arranger`/`NoteRow`/`AutoParam`/Undo-Redo pointers, prevents `SoundEditor` navigation stack overflow, and fixes Slicer/OLED/AudioClip/SysEx/MIDI/Keyboard edge cases — with zero Song XML changes.
* **Smart `Shift` + Click Gold Encoder Reset (`1.1.16`)**: Pressing `Shift` + clicking either gold parameter encoder across all views (Song, Arranger, Performance, Synth/Kit/Audio/MIDI Clips, Keyboard, Sound Editor, and Automation View) deletes automation if the parameter is automated, or **resets the parameter to its default value** otherwise (undoable via `Back`, refreshes LEDs/popup/MIDI follow/automation grid; also resets Master Compressor Threshold, Ratio, Attack, Release, and Sidechain HPF while editing the compressor).
* **Clip Settings Reset Menus (`1.1.15`)**: Adds two confirmed reset entries (`Are you sure?` / `SURE`) at the bottom of Clip menus — **`Reset Mix & FX`** (`RMFX`) and **`Reset other`** (`ROTH`), clearing values and automation for the chosen category only while preserving loaded samples/wavetables, drum names, audio files/markers, MIDI/CV channels, and Song-global Reverb:
  * **Synth & Kit Row**: `Reset Mix & FX` resets Volume, Pan, Compressor, EQ, Delay, Reverb Send, ModFX, Distortion/Fold, Stutter, and Sidechain; `Reset other` resets Oscillators (keeping loaded samples/wavetables), FM Modulators, LPF/HPF Filters, Envelopes, LFOs, Unison, Portamento, Voice/Polyphony, Transpose/Cents, Arp, Bend Range, Sequence Direction, and Mod Matrix (restoring default Velocity + Expression cables while keeping Sidechain).
  * **Kit Global FX** (`Affect Entire` on): `Reset Mix & FX` resets Kit-wide Volume, Pan, Compressor, Global LPF/HPF, EQ, Delay, Reverb Send, ModFX, Distortion, Stutter, and Sidechain.
  * **Audio Clip**: `Reset Mix & FX` resets Volume, Pan, Compressor, Global LPF/HPF, EQ, Delay, Reverb Send, ModFX, Distortion, Stutter, and Sidechain; `Reset other` resets Transpose, Attack, Reverse, Pitch/Speed independence, Interpolation, and Voice Priority without unloading the audio file or markers.
  * **MIDI / CV Clip**: `Reset other` resets Arpeggiator, Sequence Direction, Bend Range, and (for MIDI) PGM/Bank/Sub-bank (`NONE`) without altering channel routing.
* **Live Hold-to-View Firmware Diagnostics (`1.1.15`)**: Holding pads `x = 12..15` (`y = 7`) on `Settings > Firmware Version` keeps the diagnostic popup visible and refreshes values live every 250 ms (only redrawing when the text changes; `x = 15` now reports real free internal SRAM in `KB` rather than total region size).
* **Kit `Affect Entire` Batch Sound Editing (`1.1.14`)**: Holding `Affect Entire` in Sound Editor (indicated by flashing `Affect Entire` LED) now batch-edits **all Sound parameters** across all `SoundDrum` rows in a Kit (excluding Oscillator Type and patch cable strengths; safely guarded against Reverb Sidechain and child UIs).
* **Automation View Copy/Paste & Velocity View Quantize/UI Fixes (`1.1.14`)**: Adds `Learn + ◄►` / `Shift + Learn + ◄►` copy/paste in Automation View (including CV), fixes Velocity View quantize/humanize full-grid refresh and stuck UI modes, and fixes AudioClip Automation View crashes.
* **Non-Blocking Corner Saving/Loading Animation (`1.1.14`)**: Replaces full-screen `Loading...` / `Saving...` popups on OLED with a compact cyclical procedural animation in the upper-right corner (rendered on the popup layer so preset browsing and the top-right BPM stay unobstructed; saving mirrors loading).
* **Master Transpose Cents (`1.1.14`)**: The `MASTER > TRANSPOSE` menu now supports decimal **cents** fine-tuning (matching Oscillator and Modulator transpose UI); only written to XML when `cents != 0` to preserve v1.1.1 XML compatibility.
* **Comprehensive Codebase & UI-Combo Audit (`1.1.14`)**: Fixes OLED side-scroller dangling pointer, AudioClip Automation View null dereferences, `AudioRecorder` resampling screen wipe, `RECORD` release Flash write during SD routines, mono `LEFT`/`RIGHT` threshold channel isolation, `SoundEditor` Affect Entire child-UI softlocks, `PerformanceSessionView` `Shift+Keyboard` exit bug, and more.
* **Inline Menu Rendering (`1.1.11`)**: Toggle (`ON`/`OFF`) checkboxes, submenu `>` arrows, and inline parameter values in OLED menus.
* **Playback-Friendly OLED Scrolling (`1.1.11`)**: Long scrolling text automatically pauses during playback to reduce visual clutter and OLED refresh overhead.
* **Popup Stability Fix (`1.1.11`)**: Guards `OLED::popupText()` against out-of-bounds access on very long text strings.
* **Improved Scale Mode Popups (`1.1.11`)**: Root note + scale name shown on entering Scale Mode, changing root note, or long-pressing `Scale`.
* **Faster Arranger View Clip Rendering (`1.1.11`)**: Arranger clip pads no longer read note data when rendering (using integer modulo loop boundaries), improving Arranger UI performance.

### 5. Threshold Recording (`1.1.13`, v1.3.0 Backport + Follow-Up Fixes)
* **Global Setting (Flash ROM)**: `SETTINGS > RECORDING > THRESHOLD RECORDING (THRE) > MODE` (`DISABLED` / `LOW` / `MEDIUM` / `HIGH`), persisted in FlashStorage (no Song XML changes — full v1.1.1 XML compatibility).
* **Quick Shortcut**: Hold **`Record` + turn `Select`** from any view to view or change the global mode directly (persisted to Flash ROM on `Record` release).
* **Behavior**: When enabled, external audio recording (Line In / Microphone) waits (`Waiting` / `WAIT`) until the input signal exceeds the chosen threshold before starting (`Recording` / `REC`), preserving attack transients via a rolling pre-roll buffer (≥ 256 samples).
* **Scope**: Applies only to external audio recorded to **Kit rows** and the **first tempoless Audio Clip** (setting song tempo from the moment audio crosses the threshold until recording stops). Synced audio clips and internal resampling are unaffected. Includes upstream 1.3.x fixes for rolling pre-roll margin accuracy, non-tempoless clip exclusion, and 64-bit RMS overflow protection.

---

## About the Deluge & Upstream Project

The [Deluge](https://synthstrom.com/product/deluge/) from [Synthstrom Audible](https://synthstrom.com/) is a portable sequencer, synthesizer, and sampler built around a Renesas RZ/A1L processor (Arm® Cortex®-A9 @ 400 MHz, 3 MB on-chip SRAM, 64 MB SDRAM), a PIC coprocessor for pads/buttons, and either a 7-Segment or OLED display. The firmware runs bare-metal in C, C++, and assembly.

## Upstream & Community Links
* Official Community Firmware releases & documentation: [DelugeFirmware GitHub Page](https://synthstromaudible.github.io/DelugeFirmware)
* Contributing to upstream: [How to contribute to Deluge Firmware](docs/CONTRIBUTING.md)
* Toolchain & development setup: [Getting Started with Deluge Development](docs/dev/getting_started.md)
* Community discussion: [Synthstrom Forum](https://forums.synthstrom.com/) and [Discord](https://discord.gg/BnRcyFSgaT)
* Support upstream development: [Synthstrom Patreon](https://www.patreon.com/Synthstrom)
