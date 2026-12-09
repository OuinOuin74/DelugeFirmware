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

#pragma once

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <array>
#include <cstdint>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

class ImpulseResponseProcessor {
	constexpr static size_t IR_SIZE = 26;
	constexpr static size_t IR_BUFFER_SIZE = (IR_SIZE - 1);

	constexpr static std::array<int32_t, IR_SIZE> ir = {
	    -3203916,   8857848,   24813136,  41537808, 35217472,  15195632,  -27538592, -61984128, 1944654848,
	    1813580928, 438462784, 101125088, 6042048,  -22429488, -46218864, -56638560, -64785312, -52108528,
	    -37256992,  -11863856, 1390352,   14663296, 12784464,  14254800,  5690912,   4490736,
	};

	// Pre-halved coefficients for NEON vqrdmulh_s32: since every ir[i] is even,
	// vqrdmulh_s32(x, ir[i] >> 1) == round((2 * x * (ir[i] / 2)) / 2^32) == multiply_32x32_rshift32_rounded(x, ir[i]).
	constexpr static std::array<int32_t, IR_SIZE> irHalf = [] {
		std::array<int32_t, IR_SIZE> out{};
		for (size_t i = 0; i < IR_SIZE; i++) {
			out[i] = ir[i] >> 1;
		}
		return out;
	}();
	// Pairs duplicated as {irHalf[i], irHalf[i], irHalf[i+1], irHalf[i+1]} for 2-stereo-tap NEON steps (i = 1..24)
	alignas(16) constexpr static std::array<int32_t, (IR_BUFFER_SIZE - 1) * 2> irHalfPairs = [] {
		std::array<int32_t, (IR_BUFFER_SIZE - 1) * 2> out{};
		for (size_t i = 1; i < IR_BUFFER_SIZE; i += 2) {
			size_t idx = (i - 1) * 2;
			out[idx + 0] = ir[i] >> 1;
			out[idx + 1] = ir[i] >> 1;
			out[idx + 2] = ir[i + 1] >> 1;
			out[idx + 3] = ir[i + 1] >> 1;
		}
		return out;
	}();

public:
	ImpulseResponseProcessor() = default;

	[[gnu::always_inline]] inline void process(const StereoSample input, StereoSample& output) {
#if defined(__ARM_NEON)
		int32x2_t vIn = vld1_s32(&input.l);
		int32x4_t qIn = vcombine_s32(vIn, vIn);

		// Output tap 0
		int32x2_t vBuf0 = vld1_s32(&buffer_[0].l);
		int32x2_t vOut = vadd_s32(vBuf0, vqrdmulh_s32(vIn, vdup_n_s32(irHalf[0])));
		vst1_s32(&output.l, vOut);

		// Process 2 stereo taps (4 int32 lanes) per iteration across taps 1..24 (24 taps total)
		static_assert((IR_BUFFER_SIZE - 1) % 2 == 0);
		const int32_t* irPairPtr = irHalfPairs.data();
		for (size_t i = 1; i < IR_BUFFER_SIZE; i += 2, irPairPtr += 4) {
			int32x4_t qBuf = vld1q_s32(&buffer_[i].l);
			int32x4_t qCoeff = vld1q_s32(irPairPtr);
			int32x4_t qRes = vaddq_s32(qBuf, vqrdmulhq_s32(qIn, qCoeff));
			vst1q_s32(&buffer_[i - 1].l, qRes);
		}

		// Final tap 25
		vst1_s32(&buffer_[IR_BUFFER_SIZE - 1].l, vqrdmulh_s32(vIn, vdup_n_s32(irHalf[IR_BUFFER_SIZE])));
#else
		output.l = buffer_[0].l + multiply_32x32_rshift32_rounded(input.l, ir[0]);
		output.r = buffer_[0].r + multiply_32x32_rshift32_rounded(input.r, ir[0]);

		for (int32_t i = 1; i < IR_BUFFER_SIZE; i++) {
			buffer_[i - 1].l = buffer_[i].l + multiply_32x32_rshift32_rounded(input.l, ir[i]);
			buffer_[i - 1].r = buffer_[i].r + multiply_32x32_rshift32_rounded(input.r, ir[i]);
		}

		buffer_[IR_BUFFER_SIZE - 1].l = multiply_32x32_rshift32_rounded(input.l, ir[IR_BUFFER_SIZE]);
		buffer_[IR_BUFFER_SIZE - 1].r = multiply_32x32_rshift32_rounded(input.r, ir[IR_BUFFER_SIZE]);
#endif
	}

private:
	alignas(8) std::array<StereoSample, IR_BUFFER_SIZE> buffer_{};
};
