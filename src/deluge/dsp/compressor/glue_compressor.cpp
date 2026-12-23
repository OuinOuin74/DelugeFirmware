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
#include "dsp/compressor/glue_compressor.h"

#include "dsp/master_bus.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace deluge::dsp {
namespace {

/// Per-sample gain stored as gain * 2^30 (multiply_32x32_rshift32(...) << 2 yields sample * gain).
constexpr q31_t kGlueGainScale{1 << 30};
constexpr float kGlueKneeHalf{kGlueKneeDb * 0.5f};
constexpr float kGlueKneeStart{kGlueThresholdDb - kGlueKneeHalf};
constexpr float kGlueKneeEnd{kGlueThresholdDb + kGlueKneeHalf};
constexpr float kGlueFraction{1.f - 1.f / kGlueRatio};
constexpr float kGlueKneeCoeff{kGlueFraction / (2.f * kGlueKneeDb)};
constexpr float kGlueInvFullScaleSq{1.f / (float(kMasterBusFullScale) * float(kMasterBusFullScale))};
constexpr float kGlueMinMeanSqNorm{1e-14f}; // Matches (1e-7f)^2 floor (-140 dBFS)
constexpr float kGlueTenOverLn10{4.3429448190325182765f};
constexpr float kGlueLn10Over20{0.1151292546497022842f};

} // namespace

void GlueCompressor::setup() {
	a_ = (-1000.f / kMasterBusSampleRate) / kGlueAttackMs;
	r_ = (-1000.f / kMasterBusSampleRate) / kGlueReleaseMs;
	detectorSamples_ = kGlueDetectorMs * kMasterBusSampleRate / 1000.f;
	makeupG2_ = (q31_t)lrintf(expf(kGlueMakeupDb * kGlueLn10Over20) * float(kGlueGainScale));
	lastNumSamples_ = 0;
	configured_ = true;
}

void GlueCompressor::reset() {
	if (!configured_) {
		setup();
	}
	gr_ = 0.f;
	meanSquare_ = 0.f;
	// Start at makeup gain so the first window after reset or toggle-on has no volume dip.
	currentG2_ = makeupG2_;
}

[[gnu::hot]] void GlueCompressor::render(StereoSample* buffer, int32_t numSamples) {
	if (numSamples <= 0) {
		return;
	}
	if (!configured_) {
		setup();
	}

	// Cache window-length-dependent coefficients (steady-state windows are almost always identical length).
	if (numSamples != lastNumSamples_) {
		const float n = float(numSamples);
		lastNumSamples_ = numSamples;
		invNumSamples_ = 1.f / n;
		detectorAlpha_ = n / (n + detectorSamples_);
		attackDecay_ = expf(a_ * n);
		releaseDecay_ = expf(r_ * n);
	}

	// Detector: bit-exact mean square of stereo-linked peak magnitude (NEON 4 stereo samples/iter).
	int64_t sum = 0;
	int32_t i = 0;
#if defined(__ARM_NEON)
	int64x2_t accLo = vdupq_n_s64(0);
	int64x2_t accHi = vdupq_n_s64(0);
	for (; i + 4 <= numSamples; i += 4) {
		int32x4x2_t lr = vld2q_s32(reinterpret_cast<int32_t const*>(buffer + i));
		int32x4_t m = vmaxq_s32(vabsq_s32(lr.val[0]), vabsq_s32(lr.val[1]));
		int32x2_t mLo = vget_low_s32(m);
		int32x2_t mHi = vget_high_s32(m);
		accLo = vmlal_s32(accLo, mLo, mLo);
		accHi = vmlal_s32(accHi, mHi, mHi);
	}
	int64x2_t acc = vaddq_s64(accLo, accHi);
	sum = vgetq_lane_s64(acc, 0) + vgetq_lane_s64(acc, 1);
#endif
	for (; i < numSamples; i++) {
		q31_t m = std::max(std::abs(buffer[i].l), std::abs(buffer[i].r));
		sum += (int64_t)m * m;
	}

	// Smooth mean square across render windows and convert directly to dBFS without sqrtf.
	meanSquare_ += (float(sum) * invNumSamples_ - meanSquare_) * detectorAlpha_;
	const float normMeanSq = meanSquare_ * kGlueInvFullScaleSq;
	const float levelDb = kGlueTenOverLn10 * logf(normMeanSq > kGlueMinMeanSqNorm ? normMeanSq : kGlueMinMeanSqNorm);

	// Soft-knee gain computer.
	float targetGr = 0.f;
	if (levelDb > kGlueKneeEnd) {
		targetGr = kGlueFraction * (levelDb - kGlueThresholdDb);
	}
	else if (levelDb > kGlueKneeStart) {
		const float t = levelDb - kGlueKneeStart;
		targetGr = kGlueKneeCoeff * t * t;
	}

	// One-pole envelope on gain reduction (uses cached expf coefficients).
	q31_t targetG2;
	if (targetGr == 0.f && gr_ < 1e-4f) {
		gr_ = 0.f;
		targetG2 = makeupG2_;
	}
	else {
		const float decay = (targetGr > gr_) ? attackDecay_ : releaseDecay_;
		gr_ = targetGr + decay * (gr_ - targetGr);
		const float gain = expf((kGlueMakeupDb - gr_) * kGlueLn10Over20);
		targetG2 = std::clamp((q31_t)lrintf(gain * float(kGlueGainScale)), q31_t{0}, INT32_MAX);
	}

	// Apply gain across the window (constant fast-path or linear ramp), NEON-accelerated.
	q31_t g = currentG2_;
	if (targetG2 == g) {
		int32_t j = 0;
#if defined(__ARM_NEON)
		const int32x4_t gVec = vdupq_n_s32(g);
		int32_t* raw = reinterpret_cast<int32_t*>(buffer);
		const int32_t numInts = numSamples * 2;
		for (; j + 4 <= numInts; j += 4) {
			int32x4_t v = vld1q_s32(raw + j);
			v = vshlq_n_s32(vqrdmulhq_s32(v, gVec), 1);
			vst1q_s32(raw + j, v);
		}
		for (; j < numInts; j++) {
			raw[j] = multiply_32x32_rshift32(raw[j], g) << 2;
		}
#else
		for (; j < numSamples; j++) {
			buffer[j].l = multiply_32x32_rshift32(buffer[j].l, g) << 2;
			buffer[j].r = multiply_32x32_rshift32(buffer[j].r, g) << 2;
		}
#endif
	}
	else {
		const q31_t increment = (targetG2 - g) / numSamples;
		int32_t j = 0;
#if defined(__ARM_NEON)
		const int32_t g1 = g + increment;
		const int32_t g2 = g1 + increment;
		int32x4_t gVec = {g1, g1, g2, g2};
		const int32x4_t stepVec = vdupq_n_s32(increment * 2);
		int32_t* raw = reinterpret_cast<int32_t*>(buffer);
		for (; j + 2 <= numSamples; j += 2) {
			int32x4_t v = vld1q_s32(raw + j * 2);
			v = vshlq_n_s32(vqrdmulhq_s32(v, gVec), 1);
			vst1q_s32(raw + j * 2, v);
			gVec = vaddq_s32(gVec, stepVec);
		}
		g += increment * j;
#endif
		for (; j < numSamples; j++) {
			g += increment;
			buffer[j].l = multiply_32x32_rshift32(buffer[j].l, g) << 2;
			buffer[j].r = multiply_32x32_rshift32(buffer[j].r, g) << 2;
		}
		currentG2_ = g;
	}
}

} // namespace deluge::dsp
