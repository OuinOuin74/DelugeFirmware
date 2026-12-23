/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include "definitions_cxx.hpp"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <cstdint>

// Master-bus end-of-chain stages (backported from upstream #5522 and optimized for RZ/A1L):
// - Glue Compressor: fixed-setting feedforward RMS compressor after the song's compressor.
// - Brickwall Limiter: zero-latency peak limiter after everything rendered (including metronome
//   and after the level meter reading).
// Both are controlled by global Community Features toggles (off by default, zero Song XML impact).
//
// Level domain: the song render path hard-clips at +/- kMasterBusFullScale further down, so
// 0 dBFS here is +/- 2^24.

namespace deluge::dsp {

/// 0 dBFS of the song render domain.
constexpr q31_t kMasterBusFullScale{1 << 24};

/// The sample rate the time constants below are computed at.
constexpr float kMasterBusSampleRate{kSampleRate};

// Glue compressor, fixed settings.
constexpr float kGlueThresholdDb{-10.f};
constexpr float kGlueKneeDb{6.f};
constexpr float kGlueRatio{2.f};
constexpr float kGlueDetectorMs{30.f};
constexpr float kGlueAttackMs{20.f};
constexpr float kGlueReleaseMs{200.f};
constexpr float kGlueMakeupDb{2.f};

// Brickwall limiter, fixed settings.
constexpr float kLimiterCeilingDb{-0.5f};
constexpr float kLimiterAttackMs{0.2f};
constexpr float kLimiterReleaseMs{60.f};

/// Runs the glue compressor over a rendered window in place if enabled.
/// Call for every window so toggling off->on starts cleanly from rest.
void renderMasterGlue(StereoSample* buffer, int32_t numSamples, bool enabled);

/// Runs the brickwall limiter over a rendered window in place if enabled.
/// Call for every window so toggling off->on starts cleanly from rest.
void renderMasterLimiter(StereoSample* buffer, int32_t numSamples, bool enabled);

/// Resets both master-bus stages immediately (e.g. Shift+Play panic kill switch).
void resetMasterBus();

} // namespace deluge::dsp
