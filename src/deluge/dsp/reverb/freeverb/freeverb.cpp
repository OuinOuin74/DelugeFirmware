// Reverb model implementation
//
// Written by Jezar at Dreampoint, June 2000
// http://www.dreampoint.co.uk
// This code is public domain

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

#include "dsp/reverb/freeverb/freeverb.hpp"
#include <algorithm>
#include <limits>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace deluge::dsp::reverb {

Freeverb::Freeverb() {
	// Tie the components to their buffers
	combL[0].setBuffer(bufcombL1);
	combR[0].setBuffer(bufcombR1);
	combL[1].setBuffer(bufcombL2);
	combR[1].setBuffer(bufcombR2);
	combL[2].setBuffer(bufcombL3);
	combR[2].setBuffer(bufcombR3);
	combL[3].setBuffer(bufcombL4);
	combR[3].setBuffer(bufcombR4);
	combL[4].setBuffer(bufcombL5);
	combR[4].setBuffer(bufcombR5);
	combL[5].setBuffer(bufcombL6);
	combR[5].setBuffer(bufcombR6);
	combL[6].setBuffer(bufcombL7);
	combR[6].setBuffer(bufcombR7);
	combL[7].setBuffer(bufcombL8);
	combR[7].setBuffer(bufcombR8);
	allpassL[0].setBuffer(bufallpassL1);
	allpassR[0].setBuffer(bufallpassR1);
	allpassL[1].setBuffer(bufallpassL2);
	allpassR[1].setBuffer(bufallpassR2);
	allpassL[2].setBuffer(bufallpassL3);
	allpassR[2].setBuffer(bufallpassR3);
	allpassL[3].setBuffer(bufallpassL4);
	allpassR[3].setBuffer(bufallpassR4);

	// Set default values
	allpassL[0].setFeedback(0.5f);
	allpassR[0].setFeedback(0.5f);
	allpassL[1].setFeedback(0.5f);
	allpassR[1].setFeedback(0.5f);
	allpassL[2].setFeedback(0.5f);
	allpassR[2].setFeedback(0.5f);
	allpassL[3].setFeedback(0.5f);
	allpassR[3].setFeedback(0.5f);
	setWet(initialwet);
	setRoomSize(initialroom);
	setDry(initialdry);
	setDamping(initialdamp);
	setWidth(initialwidth);

	// Buffer will be full of rubbish - so we MUST mute them
	mute();
}

void Freeverb::mute() {
	for (int32_t i = 0; i < numcombs; i++) {
		combL[i].mute();
		combR[i].mute();
	}
	for (int32_t i = 0; i < numallpasses; i++) {
		allpassL[i].mute();
		allpassR[i].mute();
	}
	reverb_send_post_lpf_ = 0;
}

#if defined(__ARM_NEON)
namespace {

template <bool Accumulate>
void processCombGroup4Neon(freeverb::Comb* combs, const int32_t* __restrict__ inBuf, int32_t* __restrict__ outBuf,
                           size_t n, int32x4_t vDamp1, int32x4_t vDamp2, int32x4_t vFeedback) {
	int32_t* __restrict__ p0 = combs[0].bufferData();
	int32_t* __restrict__ p1 = combs[1].bufferData();
	int32_t* __restrict__ p2 = combs[2].bufferData();
	int32_t* __restrict__ p3 = combs[3].bufferData();

	const int32_t s0 = combs[0].bufferSize();
	const int32_t s1 = combs[1].bufferSize();
	const int32_t s2 = combs[2].bufferSize();
	const int32_t s3 = combs[3].bufferSize();

	int32_t i0 = combs[0].getBufferIndex();
	int32_t i1 = combs[1].getBufferIndex();
	int32_t i2 = combs[2].getBufferIndex();
	int32_t i3 = combs[3].getBufferIndex();

	int32_t fsInit[4] = {combs[0].getFilterStore(), combs[1].getFilterStore(), combs[2].getFilterStore(),
	                     combs[3].getFilterStore()};
	int32x4_t vFs = vld1q_s32(fsInit);
	int32x4_t vOut = vdupq_n_s32(0);

	for (size_t k = 0; k < n; ++k) {
		vOut = vld1q_lane_s32(&p0[i0], vOut, 0);
		vOut = vld1q_lane_s32(&p1[i1], vOut, 1);
		vOut = vld1q_lane_s32(&p2[i2], vOut, 2);
		vOut = vld1q_lane_s32(&p3[i3], vOut, 3);

		vFs = vaddq_s32(vqrdmulhq_s32(vOut, vDamp2), vqrdmulhq_s32(vFs, vDamp1));
		int32x4_t vIn = vld1q_dup_s32(&inBuf[k]);
		int32x4_t vWrite = vaddq_s32(vIn, vqrdmulhq_s32(vFs, vFeedback));

		vst1q_lane_s32(&p0[i0], vWrite, 0);
		vst1q_lane_s32(&p1[i1], vWrite, 1);
		vst1q_lane_s32(&p2[i2], vWrite, 2);
		vst1q_lane_s32(&p3[i3], vWrite, 3);

		if (++i0 >= s0) {
			i0 = 0;
		}
		if (++i1 >= s1) {
			i1 = 0;
		}
		if (++i2 >= s2) {
			i2 = 0;
		}
		if (++i3 >= s3) {
			i3 = 0;
		}

		int32x2_t vPair = vadd_s32(vget_low_s32(vOut), vget_high_s32(vOut));
		int32x2_t vTotal = vpadd_s32(vPair, vPair);
		if constexpr (Accumulate) {
			int32x2_t vPrev = vld1_dup_s32(&outBuf[k]);
			vst1_lane_s32(&outBuf[k], vadd_s32(vPrev, vTotal), 0);
		}
		else {
			vst1_lane_s32(&outBuf[k], vTotal, 0);
		}
	}

	combs[0].setBufferIndex(i0);
	combs[1].setBufferIndex(i1);
	combs[2].setBufferIndex(i2);
	combs[3].setBufferIndex(i3);

	vst1q_s32(fsInit, vFs);
	combs[0].setFilterStore(fsInit[0]);
	combs[1].setFilterStore(fsInit[1]);
	combs[2].setFilterStore(fsInit[2]);
	combs[3].setFilterStore(fsInit[3]);
}

void processAllpassBlockNeon(freeverb::Allpass& ap, int32_t* __restrict__ data, size_t n) {
	int32_t* __restrict__ buf = ap.bufferData();
	const int32_t size = ap.bufferSize();
	int32_t idx = ap.getBufferIndex();

	size_t remaining = n;
	int32_t* __restrict__ dPtr = data;
	while (remaining > 0) {
		size_t seg = std::min<size_t>(remaining, static_cast<size_t>(size - idx));
		int32_t* __restrict__ bPtr = &buf[idx];

		size_t k = 0;
		for (; k + 4 <= seg; k += 4) {
			int32x4_t vIn = vld1q_s32(dPtr + k);
			int32x4_t vBuf = vld1q_s32(bPtr + k);
			vst1q_s32(dPtr + k, vsubq_s32(vBuf, vIn));
			vst1q_s32(bPtr + k, vaddq_s32(vIn, vshrq_n_s32(vBuf, 1)));
		}
		for (; k < seg; ++k) {
			int32_t in = dPtr[k];
			int32_t bufout = bPtr[k];
			dPtr[k] = bufout - in;
			bPtr[k] = in + (bufout >> 1);
		}

		dPtr += seg;
		remaining -= seg;
		idx += static_cast<int32_t>(seg);
		if (idx >= size) {
			idx = 0;
		}
	}

	ap.setBufferIndex(idx);
}

} // namespace
#endif

void Freeverb::process(std::span<int32_t> input, std::span<StereoSample> output) {
	// HPF on reverb input, cos if it has DC offset, the reverb magnifies that, and the sound farts out
	int32_t postLpf = reverb_send_post_lpf_;
	for (int32_t& reverb_sample : input) {
		int32_t distance_to_go_l = reverb_sample - postLpf;
		postLpf += distance_to_go_l >> 11;
		reverb_sample -= postLpf;
	}
	reverb_send_post_lpf_ = postLpf;

#if defined(__ARM_NEON)
	static_assert(numcombs == 8 && numallpasses == 4);
	// Chunk size must remain strictly smaller than the shortest allpass delay (allpasstuningL4 == 225)
	// so vectorized allpass segments never overlap with samples written in the same chunk.
	constexpr size_t kChunkSize = 128;
	static_assert(kChunkSize < allpasstuningL4);

	alignas(16) int32_t sumL[kChunkSize];
	alignas(16) int32_t sumR[kChunkSize];

	const int32x4_t vDamp1 = vdupq_n_s32(combL[0].getDamp1());
	const int32x4_t vDamp2 = vdupq_n_s32(combL[0].getDamp2());
	const int32x4_t vFeedback = vdupq_n_s32(combL[0].getFeedback());
	const int32_t w2 = wet2;
	const int32_t panL = this->getPanLeft();
	const int32_t panR = this->getPanRight();

	const size_t totalFrames = input.size();
	for (size_t offset = 0; offset < totalFrames; offset += kChunkSize) {
		const size_t n = std::min(kChunkSize, totalFrames - offset);
		const int32_t* inPtr = input.data() + offset;
		StereoSample* outPtr = output.data() + offset;

		// Accumulate 8 parallel comb filters per channel (4 at a time in NEON)
		processCombGroup4Neon<false>(&combL[0], inPtr, sumL, n, vDamp1, vDamp2, vFeedback);
		processCombGroup4Neon<true>(&combL[4], inPtr, sumL, n, vDamp1, vDamp2, vFeedback);
		processCombGroup4Neon<false>(&combR[0], inPtr, sumR, n, vDamp1, vDamp2, vFeedback);
		processCombGroup4Neon<true>(&combR[4], inPtr, sumR, n, vDamp1, vDamp2, vFeedback);

		// Feed through 4 allpass filters in series per channel (4 samples at a time in NEON)
		for (int32_t i = 0; i < numallpasses; ++i) {
			processAllpassBlockNeon(allpassL[i], sumL, n);
			processAllpassBlockNeon(allpassR[i], sumR, n);
		}

		// Calculate stereo width and mix into output (preserving exact out_l -> out_r dependency)
		for (size_t k = 0; k < n; ++k) {
			int32_t out_l = sumL[k];
			int32_t out_r = sumR[k];
			out_l = (out_l + multiply_32x32_rshift32_rounded(out_r, w2)) << 1;
			out_r = (out_r + multiply_32x32_rshift32_rounded(out_l, w2)) << 1;
			outPtr[k].l += multiply_32x32_rshift32_rounded(out_l, panL);
			outPtr[k].r += multiply_32x32_rshift32_rounded(out_r, panR);
		}
	}
#else
	for (size_t frame = 0; frame < input.size(); frame++) {
		ProcessOne(input[frame], output[frame]);
	}
#endif
}

void Freeverb::update() {
	// Recalculate internal values after parameter change

	wet1 = wet * (width / 2 + 0.5f);
	wet2 = (((float)1 - width) / 2) / (width / 2 + 0.5f) * std::numeric_limits<int32_t>::max();

	gain = fixedgain * std::numeric_limits<int32_t>::max();

	for (size_t i = 0; i < numcombs; i++) {
		combL[i].setFeedback(roomsize * std::numeric_limits<int32_t>::max());
		combR[i].setFeedback(roomsize * std::numeric_limits<int32_t>::max());
	}

	for (size_t i = 0; i < numcombs; i++) {
		combL[i].setDamp(damp);
		combR[i].setDamp(damp);
	}
}

} // namespace deluge::dsp::reverb
