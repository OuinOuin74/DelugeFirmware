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

// Zero-latency brickwall limiter for the master bus.
// Optimized for RZ/A1L Cortex-A9: pure fixed-point integer peak envelope on the normal
// (non-limiting) path with zero ARM<->VFP transfers and zero unnecessary buffer writes,
// falling back to a single VFP division only on samples where limiting is active, plus a
// strict brickwall clamp at +/- ceiling_.

namespace deluge::dsp {

class BrickwallLimiter {
public:
	void setup();
	void reset();
	void render(StereoSample* buffer, int32_t numSamples);

private:
	q31_t attackCoeffQ31_ = 0;    ///< Per-sample rising one-pole coefficient in Q31
	q31_t releaseCoeffQ31_ = 0;   ///< Per-sample falling one-pole coefficient in Q31
	int32_t envQ4_ = 0;           ///< Peak envelope in render-domain units << 4 (1/16 LSB precision)
	q31_t ceiling_ = 0;           ///< Output ceiling in render-domain units
	int32_t ceilingQ4_ = 0;       ///< Output ceiling << 4
	float ceilingGainNumer_ = 0.; ///< Precomputed float(ceilingQ4_) * maxSafeQ31Float (1 VFP div per limited sample)
	bool configured_ = false;
};

} // namespace deluge::dsp
