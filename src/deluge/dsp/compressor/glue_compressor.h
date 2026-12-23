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

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <cstdint>

// Fixed-setting stereo-linked feedforward RMS compressor for the master bus ("glue").
// Optimized for RZ/A1L Cortex-A9: NEON vectorized peak-square detector & gain stage,
// cached per-window exponential coefficients, and sqrt-free dB computation.

namespace deluge::dsp {

class GlueCompressor {
public:
	void setup();
	void reset();
	void render(StereoSample* buffer, int32_t numSamples);

private:
	float a_ = 0.f;               ///< Per-sample attack rate (-1000 / (fs * attackMs))
	float r_ = 0.f;               ///< Per-sample release rate (-1000 / (fs * releaseMs))
	float detectorSamples_ = 0.f; ///< Detector time constant in samples
	float meanSquare_ = 0.f;      ///< Detector mean square, smoothed across render windows
	float gr_ = 0.f;              ///< Enveloped gain reduction, dB

	// Cached per-window-length coefficients (avoid expf + float divisions when numSamples is constant)
	int32_t lastNumSamples_ = 0;
	float invNumSamples_ = 0.f;
	float detectorAlpha_ = 0.f;
	float attackDecay_ = 0.f;
	float releaseDecay_ = 0.f;

	q31_t makeupG2_ = 0;  ///< Rest makeup gain as gain * 2^30
	q31_t currentG2_ = 0; ///< Gain applied to the previous sample, as gain * 2^30
	bool configured_ = false;
};

} // namespace deluge::dsp
