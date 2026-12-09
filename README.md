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
* **Targeted Ergonomics & OLED Display Improvements**: Streamlined playback start behavior and richer at-a-glance status information on OLED units (detailed below).

Prebuilt `.bin` binaries are published on the [Releases](https://github.com/OuinOuin74/DelugeFirmware/releases) page.

---

## Ergonomics & Key Combination Changes

| Shortcut | Context | Behavior |
| :--- | :--- | :--- |
| **`Play`** | Stopped in a Clip, Arranger, or other timeline view | Starts playback from the **current horizontal pad scroll position** (no need to hold `◄►` + `Play`). In Song / Performance views (no timeline scroll), starts normally. |
| **`Shift` + `Play`** | Stopped in any timeline view | Forces playback to start from the **beginning (position 0)**. |
| **`Shift` + `Play`** | **While playing** | **Panic / Kill Switch**: stops playback and **immediately silences all sound** — cuts all active voices (synths, kits, audio tracks) and clears all Delay, ModFX (Chorus / Flanger / Phaser / GrainFX), Stutter, Compressor, and global Reverb buffers. *(Pressing `Play` alone still stops normally and lets FX tails decay naturally.)* |
| **`◄►` (Horizontal encoder press) + `Play`** | Stopped | Still starts from the current scroll position (preserved for compatibility). |
| **Top row pad `x = 12` (`y = 7`)** | `Settings > Firmware Version` | Displays a popup with the live filtered **battery / system voltage in `mV`** (next to the built-in diagnostic pads: `x = 13` PIC firmware version, `x = 14` active voices, `x = 15` available internal RAM). |

---

## OLED Display Changes

*(These visual changes apply to OLED-equipped Deluge units.)*

### 1. Song & Arranger View Layout
Backported from Community Firmware v1.3.0:
* **Top-right**: Metronome icon + **live BPM** (updates dynamically whenever tempo changes).
* **Center**: Current **song name** (or `UNSAVED`), with automatic horizontal scrolling for long titles.
* **Bottom-left**: Current **root note and scale** name.

### 2. Clip Section / `Unique` Indicator
Displays **`Section N`** (1-based) or **`Unique`** (for arrangement-only white clips) on the 3rd line of the OLED wherever a clip is shown:
* **Song View**: while holding a clip pad.
* **Arranger View**: while holding a clip instance or turning `Select` to cycle through sections / `Unique`.
* **Clip Views & Keyboard View**: continuously visible inside `Synth`, `Kit`, `Audio`, `MIDI`, and `CV` clips, as well as while browsing presets, MIDI/CV channels, or changing output types.

### 3. Battery Icon & Percentage Indicator (Top-Left)
Positioned in the **top-left corner**, symmetrical to the metronome + BPM on the top-right:
* **On battery**: Displays a dynamic **10×7 battery icon** (0–5 charge bars) + estimated percentage (**`0%`–`100%`**), mapped from the internal ADC (`SYS_VOLT_SENSE`) via a piecewise-linear 18650 Li-ion discharge curve aligned with the Deluge's hardware low-battery LED thresholds (`3200 mV` solid red ≈ `10%`, `2900 mV` blinking ≈ `3%`), with `20 mV` hysteresis to prevent flicker.
* **On external power (USB / 9–12 V DC)**: When system voltage rises above `4300 mV` (exits below `4230 mV`), displays a **charging lightning-bolt icon + `CHG`** instead of an inaccurate percentage.
* **Smart non-overlapping placement across views**:
  * **Icon + text**: Song View, Arranger View, Performance View (normal mode), and Clip / Keyboard views for `Synth`, `Kit`, `MPE zone`, and `Internal`.
  * **Compact text only** (automatic fallback): Clip views with narrower top margins (`Audio track`, `MIDI channel`).
  * **Automatically hidden**: `CV / gate channel`, Performance edit mode, Settings menus, file/preset browsers, Automation view, Sample Marker editor, and popups — never overlaps existing text.
* *Hardware note*: Because the Deluge measures system rail voltage rather than using a dedicated coulomb-counting fuel gauge, the percentage is an approximation (roughly ±5–10% depending on cell wear and load such as LED brightness or internal speaker), and true cell percentage cannot be read while externally powered.

---

## About the Deluge & Upstream Project

The [Deluge](https://synthstrom.com/product/deluge/) from [Synthstrom Audible](https://synthstrom.com/) is a portable sequencer, synthesizer, and sampler built around a Renesas RZ/A1L processor (Arm® Cortex®-A9 @ 400 MHz, 3 MB on-chip SRAM, 64 MB SDRAM), a PIC coprocessor for pads/buttons, and either a 7-Segment or OLED display. The firmware runs bare-metal in C, C++, and assembly.

## Upstream & Community Links
* Official Community Firmware releases & documentation: [DelugeFirmware GitHub Page](https://synthstromaudible.github.io/DelugeFirmware)
* Contributing to upstream: [How to contribute to Deluge Firmware](docs/CONTRIBUTING.md)
* Toolchain & development setup: [Getting Started with Deluge Development](docs/dev/getting_started.md)
* Community discussion: [Synthstrom Forum](https://forums.synthstrom.com/) and [Discord](https://discord.gg/BnRcyFSgaT)
* Support upstream development: [Synthstrom Patreon](https://www.patreon.com/Synthstrom)
