/*
 * Copyright © 2026 Mark Adams / Synthstrom Audible Limited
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
#include "util/lookuptables/lookuptables.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

#if defined(__ARM_NEON)
#include <arm_neon.h>

/// Vectorized and templated sample reading for 2, 3, or 4 bytes per value (backport of #5555 using direct ARM NEON).
///
/// A "position" points where the firmware's play positions do: (4 - byteDepth) bytes before the value's first byte.
/// Calls may read up to 24 bytes past the last requested value (or before the first when reversed); every Cluster
/// provides CACHE_LINE_SIZE (32) bytes of padding both before data[0] (Cluster::dummy) and after data[clusterSize].
namespace deluge::dsp::sample_reading {

constexpr uint32_t kPhaseMask = (1u << 24) - 1u;
constexpr uint8_t kNone = 0xFF; // Out of range for VTBL, produces 0

/// Reverses 4 lanes of int32x4_t: {a, b, c, d} -> {d, c, b, a}
[[gnu::always_inline]] inline int32x4_t reverse4(int32x4_t v) {
	int32x4_t rev64 = vrev64q_s32(v);
	return vcombine_s32(vget_high_s32(rev64), vget_low_s32(rev64));
}

/// Loads four values starting at pos in memory order as Q31
template <int32_t byteDepth>
[[gnu::always_inline]] inline int32x4_t loadFour(char const* pos) {
	auto const* bytes = reinterpret_cast<uint8_t const*>(pos);
	if constexpr (byteDepth == 2) {
		int16x4_t s16 = vreinterpret_s16_u8(vld1_u8(bytes + 2));
		return vshll_n_s16(s16, 16);
	}
	else if constexpr (byteDepth == 3) {
		static constexpr uint8_t kSpread[8] = {kNone, 1, 2, 3, kNone, 4, 5, 6};
		const uint8x8_t spread = vld1_u8(kSpread);
		uint8x8_t lo = vtbl1_u8(vld1_u8(bytes), spread);
		uint8x8_t hi = vtbl1_u8(vld1_u8(bytes + 6), spread);
		return vreinterpretq_s32_u8(vcombine_u8(lo, hi));
	}
	else {
		return vreinterpretq_s32_u8(vld1q_u8(bytes));
	}
}

/// Loads just the top 16 bits of four values starting at pos (used for windowed sinc interpolation)
template <int32_t byteDepth>
[[gnu::always_inline]] inline int16x4_t loadFourTops(char const* pos) {
	auto const* bytes = reinterpret_cast<uint8_t const*>(pos);
	if constexpr (byteDepth == 2) {
		return vreinterpret_s16_u8(vld1_u8(bytes + 2));
	}
	else if constexpr (byteDepth == 3) {
		static constexpr uint8_t kFirstThree[8] = {0, 1, 3, 4, 6, 7, kNone, kNone};
		static constexpr uint8_t kLast[8] = {kNone, kNone, kNone, kNone, kNone, kNone, 6, 7};
		uint8x8_t out = vtbl1_u8(vld1_u8(bytes + 2), vld1_u8(kFirstThree));
		out = vtbx1_u8(out, vld1_u8(bytes + 5), vld1_u8(kLast));
		return vreinterpret_s16_u8(out);
	}
	else {
		return vshrn_n_s32(vreinterpretq_s32_u8(vld1q_u8(bytes)), 16);
	}
}

/// A level that steps before each frame (unsigned so wrapping is well-defined).
class Level {
public:
	[[gnu::always_inline]] Level(int32_t from, int32_t increment) {
		const uint32_t inc = static_cast<uint32_t>(increment);
		const uint32_t next = static_cast<uint32_t>(from) + inc;
		alignas(16) const uint32_t init[4] = {next, next + inc, next + 2u * inc, next + 3u * inc};
		levels_ = vld1q_u32(init);
		step_ = vdupq_n_u32(4u * inc);
	}

	[[gnu::always_inline]] int32x4_t nextFour() {
		const uint32x4_t now = levels_;
		levels_ = vaddq_u32(levels_, step_);
		return vreinterpretq_s32_u32(now);
	}

private:
	uint32x4_t levels_;
	uint32x4_t step_;
};

[[gnu::always_inline]] inline void addAtLevel(int32_t* out, int32x4_t values, int32x4_t levels) {
	int32x4_t acc = vld1q_s32(out);
	acc = vsraq_n_s32(acc, vqrdmulhq_s32(values, levels), 1);
	vst1q_s32(out, acc);
}

/// Adds four frames (interleaved if stereo) to out at levels.
template <int32_t channels, int32_t channelsOut>
[[gnu::always_inline]] inline void addFrames(int32_t* out, int32x4_t first, int32x4_t second, int32x4_t levels) {
	if constexpr (channels == 1) {
		addAtLevel(out, first, levels);
	}
	else if constexpr (channelsOut == 1) {
		int32x4x2_t lr = vuzpq_s32(first, second);
		int32x4_t mono = vaddq_s32(vshrq_n_s32(lr.val[0], 1), vshrq_n_s32(lr.val[1], 1));
		addAtLevel(out, mono, levels);
	}
	else {
		int32x4x2_t zipped = vzipq_s32(levels, levels);
		addAtLevel(out, first, zipped.val[0]);
		addAtLevel(out + 4, second, zipped.val[1]);
	}
}

/// Runs body for each group of four frames; handles trailing 1..3 frames via a small aligned stack buffer.
template <int32_t channelsOut, typename Body>
[[gnu::always_inline]] inline void forEachFourFrames(int32_t* out, int32_t frames, Body body) {
	for (; frames >= 4; frames -= 4) {
		body(out);
		out += 4 * channelsOut;
	}
	if (frames > 0) {
		alignas(16) std::array<int32_t, 4 * channelsOut> rest{};
		for (int32_t i = 0; i < frames * channelsOut; i++) {
			rest[i] = out[i];
		}
		body(rest.data());
		for (int32_t i = 0; i < frames * channelsOut; i++) {
			out[i] = rest[i];
		}
	}
}

/// Adds native (uninterpolated) frames to out and returns the advanced source position.
template <int32_t byteDepth, int32_t channels, int32_t channelsOut, bool reversed>
[[gnu::noinline]] char* readNative(char* pos, int32_t* __restrict__ out, int32_t frames, int32_t level,
                                   int32_t levelIncrement) {
	constexpr int32_t kFrameBytes = byteDepth * channels;
	constexpr int32_t kJump = reversed ? -kFrameBytes : kFrameBytes;
	char const* from = pos;
	Level levels{level, levelIncrement};
	forEachFourFrames<channelsOut>(out, frames, [&](int32_t* to) __attribute__((always_inline)) {
		int32x4_t first;
		int32x4_t second;
		if constexpr (channels == 1) {
			first = loadFour<byteDepth>(reversed ? from - 3 * kFrameBytes : from);
			if constexpr (reversed) {
				first = reverse4(first);
			}
		}
		else if constexpr (reversed) {
			// Reverse frame order while keeping L before R within each stereo frame.
			const auto swapFrames = [](int32x4_t v) __attribute__((always_inline)) {
				return vcombine_s32(vget_high_s32(v), vget_low_s32(v));
			};
			first = swapFrames(loadFour<byteDepth>(from - kFrameBytes));
			second = swapFrames(loadFour<byteDepth>(from - 3 * kFrameBytes));
		}
		else {
			first = loadFour<byteDepth>(from);
			second = loadFour<byteDepth>(from + 2 * kFrameBytes);
		}
		from += 4 * kJump;
		addFrames<channels, channelsOut>(to, first, second, levels.nextFour());
	});
	return pos + frames * kJump;
}

/// Resampling state for windowed sinc reads.
struct ResampleState {
	char* pos;
	uint32_t phase;
};

constexpr int32_t kTaps = kInterpolationMaxNumSamples;
constexpr int32_t kMaxFramesGathered = 128;

/// Gathered frames to interpolate between, newest first (matching SampleLowLevelReader::interpolationBuffer).
template <int32_t channels>
struct GatheredFrames {
	static constexpr int32_t kHistoryAt = kMaxFramesGathered + 4;
	alignas(16) std::array<std::array<int16_t, kHistoryAt + kTaps>, channels> values;
};

/// Gathers more frames ahead of the existing history (newest first). Returns the advanced source position.
template <int32_t byteDepth, int32_t channels, bool reversed>
[[gnu::noinline]] char* gatherFrames(char* pos, GatheredFrames<channels>& gathered, int32_t frames) {
	constexpr int32_t kFrameBytes = byteDepth * channels;
	constexpr int32_t kJump = reversed ? -kFrameBytes : kFrameBytes;
	char const* from = reversed ? pos - 3 * kFrameBytes : pos;
	int16_t* leftTo = &gathered.values[0][GatheredFrames<channels>::kHistoryAt];
	int16_t* rightTo = &gathered.values[channels - 1][GatheredFrames<channels>::kHistoryAt];
	const auto store = [](int16_t*& to, int16x4_t four) __attribute__((always_inline)) {
		to -= 4;
		// Going forwards, the newest of the 4 loaded samples is last in memory -> reverse to put newest first.
		vst1_s16(to, reversed ? four : vrev64_s16(four));
	};
	for (int32_t framesLeft = frames; framesLeft > 0; framesLeft -= 4) {
		if constexpr (channels == 1) {
			store(leftTo, loadFourTops<byteDepth>(from));
		}
		else {
			int16x4x2_t lr = vuzp_s16(loadFourTops<byteDepth>(from), loadFourTops<byteDepth>(from + 2 * kFrameBytes));
			store(leftTo, lr.val[0]);
			store(rightTo, lr.val[1]);
		}
		from += 4 * kJump;
	}
	return pos + frames * kJump;
}

/// Performs windowed sinc interpolation into results (interleaved if stereo, unity level).
/// Returns the index of the newest frame used by the last interpolated sample.
template <int32_t channels>
[[gnu::noinline]] int32_t interpolateFrames(GatheredFrames<channels> const& gathered, int32_t* __restrict__ results,
                                            int32_t frames, uint32_t& phaseNow, uint32_t phaseIncrement, bool jumpFirst,
                                            int32_t whichKernel) {
	int32_t newest = GatheredFrames<channels>::kHistoryAt;
	// If !jumpFirst, subtract phaseIncrement (wrapping uint32_t) so iteration 0 lands back on phaseNow with 0 jump.
	uint32_t phase = phaseNow - (jumpFirst ? 0u : phaseIncrement);
	auto const* kernels = windowedSincKernel[whichKernel];
	for (int32_t i = 0; i < frames; i++) {
		phase += phaseIncrement;
		newest -= static_cast<int32_t>(phase >> 24);
		phase &= kPhaseMask;

		auto const* kernel = kernels[phase >> 20];
		const int16_t strength = static_cast<int16_t>((phase >> 5) & 0x7FFF);
		const auto kernelBetween = [&](int32_t tap) __attribute__((always_inline)) {
			const int16x8_t here = vld1q_s16(&kernel[tap]);
			const int16x8_t next = vld1q_s16(&kernel[kTaps + tap]);
			return vaddq_s16(here, vqrdmulhq_n_s16(vsubq_s16(next, here), strength));
		};
		const int16x8_t newerTaps = kernelBetween(0);
		const int16x8_t olderTaps = kernelBetween(8);
		const auto apply = [&](int32_t channel) __attribute__((always_inline)) {
			const int16x8_t newer = vld1q_s16(&gathered.values[channel][newest]);
			const int16x8_t older = vld1q_s16(&gathered.values[channel][newest + 8]);
			int32x4_t sum = vmull_s16(vget_low_s16(newerTaps), vget_low_s16(newer));
			sum = vmlal_s16(sum, vget_high_s16(newerTaps), vget_high_s16(newer));
			sum = vmlal_s16(sum, vget_low_s16(olderTaps), vget_low_s16(older));
			sum = vmlal_s16(sum, vget_high_s16(olderTaps), vget_high_s16(older));
			return vadd_s32(vget_low_s32(sum), vget_high_s32(sum));
		};
		if constexpr (channels == 1) {
			const int32x2_t sums = apply(0);
			results[i] = vget_lane_s32(vpadd_s32(sums, sums), 0);
		}
		else {
			const int32x2_t left = apply(0);
			const int32x2_t right = apply(1);
			vst1_s32(&results[2 * i], vpadd_s32(left, right));
		}
	}

	phaseNow = phase;
	return newest;
}

/// Windowed sinc interpolates up to `frames` samples in one gathered batch, updating `interpolationBuffer`.
/// `phaseIncrement` must be < (kMaxFramesGathered << 24).
template <int32_t byteDepth, int32_t channels, bool reversed>
[[gnu::always_inline]] inline int32_t readSinc(ResampleState& state,
                                               int16x4_t (&interpolationBuffer)[2][kInterpolationMaxNumSamples >> 2],
                                               int32_t* results, int32_t frames, uint32_t phaseIncrement,
                                               bool jumpFirst, int32_t whichKernel) {
	int32_t jumps = frames - (jumpFirst ? 0 : 1);
	int32_t framesIn = static_cast<int32_t>((static_cast<uint64_t>(phaseIncrement) * jumps + state.phase) >> 24);
	if (framesIn > kMaxFramesGathered) {
		jumps = static_cast<int32_t>(((static_cast<uint32_t>(kMaxFramesGathered) << 24) - 1u - state.phase)
		                             / phaseIncrement);
		framesIn = static_cast<int32_t>((static_cast<uint64_t>(phaseIncrement) * jumps + state.phase) >> 24);
		frames = jumps + (jumpFirst ? 0 : 1);
	}

	GatheredFrames<channels> gathered;
	auto& values = gathered.values;
	// Copy current newest-first 16-sample history from SampleLowLevelReader::interpolationBuffer.
	std::memcpy(&values[0][GatheredFrames<channels>::kHistoryAt], interpolationBuffer[0], kTaps * sizeof(int16_t));
	if constexpr (channels == 2) {
		std::memcpy(&values[1][GatheredFrames<channels>::kHistoryAt], interpolationBuffer[1], kTaps * sizeof(int16_t));
	}

	state.pos = gatherFrames<byteDepth, channels, reversed>(state.pos, gathered, framesIn);
	const int32_t newest =
	    interpolateFrames<channels>(gathered, results, frames, state.phase, phaseIncrement, jumpFirst, whichKernel);

	// Save updated newest-first 16-sample history back into interpolationBuffer.
	std::memcpy(interpolationBuffer[0], &values[0][newest], kTaps * sizeof(int16_t));
	if constexpr (channels == 2) {
		std::memcpy(interpolationBuffer[1], &values[1][newest], kTaps * sizeof(int16_t));
	}
	return frames;
}

/// Adds Q31 results to out at ramping level. Results buffer must have room for up to 3 trailing frames.
template <int32_t channels, int32_t channelsOut>
[[gnu::noinline]] void addResults(int32_t const* results, int32_t* __restrict__ out, int32_t frames, int32_t level,
                                  int32_t levelIncrement) {
	Level levels{level, levelIncrement};
	forEachFourFrames<channelsOut>(out, frames, [&](int32_t* to) __attribute__((always_inline)) {
		const int32x4_t first = vld1q_s32(results);
		const int32x4_t second = (channels == 2) ? vld1q_s32(results + 4) : first;
		results += 4 * channels;
		addFrames<channels, channelsOut>(to, first, second, levels.nextFour());
	});
}

/// Packs Q31 values as kCacheByteDepth (3) bytes each into a SampleCache cluster.
/// May write up to 5 bytes past the end (safe inside Cluster's 32-byte trailing padding).
[[gnu::noinline]] inline char* writeToCache(char* pos, int32_t const* values, int32_t numValues) {
	static_assert(kCacheByteDepth == 3);
	static constexpr uint8_t kPack[8] = {1, 2, 3, 5, 6, 7, kNone, kNone};
	const uint8x8_t pack = vld1_u8(kPack);
	for (int32_t i = 0; i < numValues; i += 2) {
		uint8x8_t two = vld1_u8(reinterpret_cast<uint8_t const*>(&values[i]));
		vst1_u8(reinterpret_cast<uint8_t*>(pos + i * kCacheByteDepth), vtbl1_u8(two, pack));
	}
	return pos + numValues * kCacheByteDepth;
}

} // namespace deluge::dsp::sample_reading
#endif // defined(__ARM_NEON)
