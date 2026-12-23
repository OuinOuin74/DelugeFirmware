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
#include "dsp/limiter/brickwall_limiter.h"

#include "dsp/master_bus.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace deluge::dsp {
namespace {

constexpr uint32_t kLimiterMaxPeakBeforeQ4{static_cast<uint32_t>(INT32_MAX >> 4)};
/// Largest single-precision float strictly less than 2^31, so converting to q31_t can never overflow.
constexpr float kMaxSafeQ31Float{2147483520.0f};
constexpr float kLimiterLn10Over20{0.1151292546497022842f};

} // namespace

void BrickwallLimiter::setup() {
	const float att = 1.f - expf(-1000.f / (kMasterBusSampleRate * kLimiterAttackMs));
	const float rel = 1.f - expf(-1000.f / (kMasterBusSampleRate * kLimiterReleaseMs));
	attackCoeffQ31_ = (q31_t)lrintf(att * ONE_Q31f);
	releaseCoeffQ31_ = (q31_t)lrintf(rel * ONE_Q31f);
	ceiling_ = (q31_t)lrintf(expf(kLimiterCeilingDb * kLimiterLn10Over20) * float(kMasterBusFullScale));
	ceilingQ4_ = ceiling_ << 4;
	ceilingGainNumer_ = float(ceilingQ4_) * kMaxSafeQ31Float;
	configured_ = true;
}

void BrickwallLimiter::reset() {
	envQ4_ = 0;
}

[[gnu::hot]] void BrickwallLimiter::render(StereoSample* buffer, int32_t numSamples) {
	if (numSamples <= 0) {
		return;
	}
	if (!configured_) {
		setup();
	}

	// Keep all hot loop state in ARM integer registers: zero VFP instructions and zero buffer writes
	// on samples below the ceiling when the limiter is not actively releasing.
	int32_t env = envQ4_;
	const q31_t ceiling = ceiling_;
	const int32_t ceilingQ4 = ceilingQ4_;
	const q31_t attQ31 = attackCoeffQ31_;
	const q31_t relQ31 = releaseCoeffQ31_;
	const float gainNumer = ceilingGainNumer_;

	for (int32_t i = 0; i < numSamples; i++) {
		q31_t l = buffer[i].l;
		q31_t r = buffer[i].r;

		// Unsigned magnitude avoids UB on INT32_MIN and compiles to branchless ARM rsblt.
		const uint32_t absL = (l < 0) ? (0u - static_cast<uint32_t>(l)) : static_cast<uint32_t>(l);
		const uint32_t absR = (r < 0) ? (0u - static_cast<uint32_t>(r)) : static_cast<uint32_t>(r);
		const uint32_t uPeak = (absL > absR) ? absL : absR;
		const int32_t peakQ4 =
		    static_cast<int32_t>((uPeak < kLimiterMaxPeakBeforeQ4) ? uPeak : kLimiterMaxPeakBeforeQ4) << 4;

		const int32_t diff = peakQ4 - env;
		const q31_t coeff = (diff > 0) ? attQ31 : relQ31;
		env += multiply_32x32_rshift32(diff, coeff) << 1;

		if (__builtin_expect(env > ceilingQ4, 0)) {
			// Single VFP division only while actively limiting; clamp guarantees strict brickwall.
			const q31_t g2 = std::min<q31_t>(static_cast<q31_t>(gainNumer / float(env)), ONE_Q31);
			l = multiply_32x32_rshift32(l, g2) << 1;
			r = multiply_32x32_rshift32(r, g2) << 1;
			buffer[i].l = std::clamp(l, -ceiling, ceiling);
			buffer[i].r = std::clamp(r, -ceiling, ceiling);
		}
		else if (__builtin_expect(uPeak > static_cast<uint32_t>(ceiling), 0)) {
			// First sample of a sudden transient before the 0.2 ms envelope rises past ceiling.
			buffer[i].l = std::clamp(l, -ceiling, ceiling);
			buffer[i].r = std::clamp(r, -ceiling, ceiling);
		}
	}

	envQ4_ = (env > 0) ? env : 0;
}

} // namespace deluge::dsp
