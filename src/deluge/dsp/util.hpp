/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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
#include "deluge/util/fixedpoint.h"
#include "deluge/util/functions.h"
#include <algorithm>
#include <cmath>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace deluge::dsp {
/**
 * Fold reduces the input by the amount it's over the level
 */
constexpr q31_t FOLD_MIN = 0.1 * ONE_Q31;
constexpr q31_t THREE_FOURTHS = 0.75 * ONE_Q31;
inline q31_t fold(q31_t input, q31_t level) {
	// no folding occurs if max is 0 or if max is greater than input
	// to keep the knob range consistent fold starts from 0 and
	// increases, decreasing would lead to a large deadspace until
	// suddenly clipping occured
	// note 9db loss
	q31_t extra = 0;
	q31_t max = level >> 8;
	if (input > max) {
		extra = input - max;
	}
	else if (input < -max) {
		extra = input + max;
	}
	// this avoids inverting the wave
	return 2 * extra - input;
}
/**
 * This approximates wavefolding by taking an input between -1 and 1
 * and producing output that flips around zero several times
 */
inline q31_t polynomialOscillatorApproximation(q31_t x) {
	// requires 1 to be ONE_Q31

	q31_t x2 = 2 * multiply_32x32_rshift32(x, x);
	q31_t x3 = 2 * multiply_32x32_rshift32(x2, x);
	// this is 4(3*x/4 - x^3) which is a nice shape
	q31_t r1 = 8 * (multiply_32x32_rshift32(THREE_FOURTHS, x) - x3);

	q31_t r2 = 2 * multiply_32x32_rshift32(r1, r1);
	q31_t r3 = 2 * multiply_32x32_rshift32(r2, r1);
	// at this point we've applied the polynomial twice
	q31_t out = 8 * (multiply_32x32_rshift32(THREE_FOURTHS, r1) - r3);

	return out;
}

inline void foldBufferPolyApproximation(q31_t* __restrict__ startSample, q31_t* endSample, q31_t level) {
	q31_t* __restrict__ currentSample = startSample;
	q31_t foldLevel = add_saturation(level, FOLD_MIN);

#if defined(__ARM_NEON)
	const int32x4_t vFoldLevel = vdupq_n_s32(foldLevel);
	const int32x4_t vThreeFourths = vdupq_n_s32(THREE_FOURTHS);
	while (currentSample + 4 <= endSample) {
		int32x4_t vC = vld1q_s32(currentSample);
		int32x4_t vX = vqshlq_n_s32(vshrq_n_s32(vqdmulhq_s32(vFoldLevel, vC), 1), 8);

		int32x4_t vX2 = vqdmulhq_s32(vX, vX);
		int32x4_t vX3 = vqdmulhq_s32(vX2, vX);
		int32x4_t vR1 = vshlq_n_s32(vsubq_s32(vshrq_n_s32(vqdmulhq_s32(vThreeFourths, vX), 1), vX3), 3);

		int32x4_t vR2 = vqdmulhq_s32(vR1, vR1);
		int32x4_t vR3 = vqdmulhq_s32(vR2, vR1);
		int32x4_t vOut = vshlq_n_s32(vsubq_s32(vshrq_n_s32(vqdmulhq_s32(vThreeFourths, vR1), 1), vR3), 3);

		vst1q_s32(currentSample, vshrq_n_s32(vOut, 7));
		currentSample += 4;
	}
#endif
	while (currentSample < endSample) {
		q31_t c = *currentSample;

		q31_t x = lshiftAndSaturate<8>(multiply_32x32_rshift32(foldLevel, c));

		// volume compensation
		*currentSample = polynomialOscillatorApproximation(x) >> 7;

		currentSample += 1;
	}
}
/**
 * foldBuffer folds a whole buffer. Works for stereo too
 */
inline void foldBuffer(q31_t* __restrict__ startSample, q31_t* endSample, q31_t foldLevel) {
	q31_t* __restrict__ currentSample = startSample;
#if defined(__ARM_NEON)
	const int32x4_t vZero = vdupq_n_s32(0);
	const int32x4_t vMax = vdupq_n_s32(foldLevel >> 8);
	const int32x4_t vFoldLevel = vdupq_n_s32(foldLevel);
	while (currentSample + 4 <= endSample) {
		int32x4_t vIn = vld1q_s32(currentSample);
		int32x4_t vExtra =
		    vaddq_s32(vmaxq_s32(vsubq_s32(vIn, vMax), vZero), vminq_s32(vaddq_s32(vIn, vMax), vZero));
		int32x4_t vOuts = vsubq_s32(vshlq_n_s32(vExtra, 1), vIn);
		int32x4_t vRes = vaddq_s32(vOuts, vshlq_n_s32(vqdmulhq_s32(vOuts, vFoldLevel), 1));
		vst1q_s32(currentSample, vRes);
		currentSample += 4;
	}
#endif
	while (currentSample < endSample) {
		q31_t outs = fold(*currentSample, foldLevel);
		// volume compensation
		*currentSample = outs + 4 * multiply_32x32_rshift32(outs, foldLevel);

		currentSample += 1;
	}
}

inline q31_t toQ31Saturating(float scaled) {
	constexpr float kMax = 2147483520.f; // Largest float < INT32_MAX (0x7FFFFF80)
	constexpr float kMin = -2147483648.f;
	return static_cast<q31_t>(std::clamp(scaled, kMin, kMax));
}
} // namespace deluge::dsp
