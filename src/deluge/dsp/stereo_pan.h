/*
 * Copyright © 2026 Mark Adams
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

#include "util/fixedpoint.h"
#include <arm_neon.h>
#include <cstdint>

namespace deluge::dsp {

// shouldDoPanning()'s full-level amplitude. Every pan has it on at least one side (both, when centred).
constexpr int32_t kPanUnityAmplitude = 1073741823;

namespace detail {
// One channel of the pan, (sample * amplitude) >> 30, or the sample itself on a unity side.
// vqdmulhq_s32 gives floor(2xa / 2^32), which only saturates when x == a == INT32_MIN, and halving that
// again rounds down to floor(xa / 2^32), so with amplitude >= 0 (pan amplitudes are in [0, 2^30]) this is exactly
// (multiply_32x32_rshift32(x, amplitude) << 2). Adding the sample directly on a unity side differs from that by
// -1..+5 LSB (about -172 dBFS), and saves three of the four vector operations for the channel.
template <bool unity>
[[gnu::always_inline]] inline int32x4_t panChannel(int32x4_t x, int32x4_t amplitude) {
	if constexpr (unity) {
		return x;
	}
	else {
		return vshlq_n_s32(vshrq_n_s32(vqdmulhq_s32(x, amplitude), 1), 2);
	}
}

template <bool unity>
[[gnu::always_inline]] inline int32_t panChannel(int32_t x, int32_t amplitude) {
	if constexpr (unity) {
		return x;
	}
	else {
		return multiply_32x32_rshift32(x, amplitude) << 2;
	}
}

template <bool unityL, bool unityR>
[[gnu::always_inline]] inline void addPannedMonoToStereo(int32_t* __restrict__ stereo, const int32_t* __restrict__ mono,
                                                         int32_t numSamples, int32_t amplitudeL, int32_t amplitudeR) {
	const int32x4_t ampL = vdupq_n_s32(amplitudeL);
	const int32x4_t ampR = vdupq_n_s32(amplitudeR);
	int32_t i = 0;
	for (; i + 4 <= numSamples; i += 4) {
		int32x4_t in = vld1q_s32(mono + i);
		int32x4x2_t lr = vld2q_s32(stereo + 2 * i);
		lr.val[0] = vaddq_s32(lr.val[0], panChannel<unityL>(in, ampL));
		lr.val[1] = vaddq_s32(lr.val[1], panChannel<unityR>(in, ampR));
		vst2q_s32(stereo + 2 * i, lr);
	}
	for (; i < numSamples; i++) {
		stereo[2 * i] += panChannel<unityL>(mono[i], amplitudeL);
		stereo[2 * i + 1] += panChannel<unityR>(mono[i], amplitudeR);
	}
}

template <bool unityL, bool unityR>
[[gnu::always_inline]] inline void addPannedStereoToStereo(int32_t* __restrict__ stereo, const int32_t* __restrict__ in,
                                                           int32_t numSamples, int32_t amplitudeL, int32_t amplitudeR) {
	const int32x4_t ampL = vdupq_n_s32(amplitudeL);
	const int32x4_t ampR = vdupq_n_s32(amplitudeR);
	int32_t i = 0;
	for (; i + 4 <= numSamples; i += 4) {
		int32x4x2_t inLR = vld2q_s32(in + 2 * i);
		int32x4x2_t lr = vld2q_s32(stereo + 2 * i);
		lr.val[0] = vaddq_s32(lr.val[0], panChannel<unityL>(inLR.val[0], ampL));
		lr.val[1] = vaddq_s32(lr.val[1], panChannel<unityR>(inLR.val[1], ampR));
		vst2q_s32(stereo + 2 * i, lr);
	}
	for (; i < numSamples; i++) {
		stereo[2 * i] += panChannel<unityL>(in[2 * i], amplitudeL);
		stereo[2 * i + 1] += panChannel<unityR>(in[2 * i + 1], amplitudeR);
	}
}
} // namespace detail

// stereo[2i] += mono[i] * amplitudeL, stereo[2i + 1] += mono[i] * amplitudeR (amplitudes are Q2.30), for i <
// numSamples. Out of line: it runs once per unison part, and inlining its call sites costs more in I-cache misses.
[[gnu::noinline]] inline void addPannedMonoToStereo(int32_t* __restrict__ stereo, const int32_t* __restrict__ mono,
                                                    int32_t numSamples, int32_t amplitudeL, int32_t amplitudeR) {
	bool unityL = amplitudeL == kPanUnityAmplitude;
	bool unityR = amplitudeR == kPanUnityAmplitude;
	if (unityL && unityR) {
		detail::addPannedMonoToStereo<true, true>(stereo, mono, numSamples, amplitudeL, amplitudeR);
	}
	else if (unityL) {
		detail::addPannedMonoToStereo<true, false>(stereo, mono, numSamples, amplitudeL, amplitudeR);
	}
	else if (unityR) {
		detail::addPannedMonoToStereo<false, true>(stereo, mono, numSamples, amplitudeL, amplitudeR);
	}
	else {
		detail::addPannedMonoToStereo<false, false>(stereo, mono, numSamples, amplitudeL, amplitudeR);
	}
}

// stereo[2i] += in[2i] * amplitudeL, stereo[2i + 1] += in[2i + 1] * amplitudeR (amplitudes are Q2.30), for i <
// numSamples.
[[gnu::noinline]] inline void addPannedStereoToStereo(int32_t* __restrict__ stereo, const int32_t* __restrict__ in,
                                                      int32_t numSamples, int32_t amplitudeL, int32_t amplitudeR) {
	bool unityL = amplitudeL == kPanUnityAmplitude;
	bool unityR = amplitudeR == kPanUnityAmplitude;
	if (unityL && unityR) {
		detail::addPannedStereoToStereo<true, true>(stereo, in, numSamples, amplitudeL, amplitudeR);
	}
	else if (unityL) {
		detail::addPannedStereoToStereo<true, false>(stereo, in, numSamples, amplitudeL, amplitudeR);
	}
	else if (unityR) {
		detail::addPannedStereoToStereo<false, true>(stereo, in, numSamples, amplitudeL, amplitudeR);
	}
	else {
		detail::addPannedStereoToStereo<false, false>(stereo, in, numSamples, amplitudeL, amplitudeR);
	}
}

} // namespace deluge::dsp
