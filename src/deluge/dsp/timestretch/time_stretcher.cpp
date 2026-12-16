/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "dsp/timestretch/time_stretcher.h"
#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "memory/memory_allocator_interface.h"
#include "model/sample/sample.h"
#include "model/sample/sample_cache.h"
#include "model/sample/sample_holder.h"
#include "model/sample/sample_playback_guide.h"
#include "model/voice/voice_sample.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/flash_storage.h"
#include "util/functions.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define MEASURE_HOP_END_PERFORMANCE 0

bool TimeStretcher::init(Sample* sample, VoiceSample* voiceSample, SamplePlaybackGuide* guide, int64_t newSamplePosBig,
                         int32_t numChannels, int32_t phaseIncrement, int32_t timeStretchRatio, int32_t playDirection,
                         int32_t priorityRating, int32_t fudgingNumSamplesTilLoop, LoopType loopingType) {

	AudioEngine::logAction("TimeStretcher::init");

	// D_PRINTLN("TimeStretcher::init");

	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		clustersForPercLookahead[l] = NULL;
		clustersForHopBack[l] = NULL;
	}
	clusterForHopRetry = NULL;
	hqMode = (!fudgingNumSamplesTilLoop && FlashStorage::defaultTimeStretchMode == TimeStretchMode::HQ);
	crossfadeCorrelationQ15 = 32767;

	for (int32_t l = 0; l < 2; l++) {
		percCacheClustersNearby[l] = NULL;
	}

	playHeadStillActive[PLAY_HEAD_OLDER] = true;
	playHeadStillActive[PLAY_HEAD_NEWER] = true;

	samplePosBig = newSamplePosBig;

	buffer = NULL;

	numTimesMissedHop = 0;

#if TIME_STRETCH_ENABLE_BUFFER
	bufferFillingMode = BUFFER_FILLING_OFF;

	if (phaseIncrement)
		reassessWhetherToBeFillingBuffer(phaseIncrement, timeStretchRatio, BUFFER_FILLING_NEWER, numChannels);

	newerHeadReadingFromBuffer = false;

	// If that did set up buffering, from the newer play-head, then just set up the "older" play-head to read from the
	// buffer
	if (bufferFillingMode == BUFFER_FILLING_NEWER) {
		olderHeadReadingFromBuffer = true;
		olderBufferReadPos = 0;
	}

	// Otherwise...
	else
#endif
	{
		olderPartReader.cloneFrom(voiceSample, fudgingNumSamplesTilLoop); // Steals reasons if fudging
		olderHeadReadingFromBuffer = false;
	}

	// Rare case of fudging
	if (fudgingNumSamplesTilLoop) {

		int32_t numSamplesIntoPreMarginToStartSource = fudgingNumSamplesTilLoop;

		if (phaseIncrement != kMaxSampleValue) {
			fudgingNumSamplesTilLoop =
			    ((uint64_t)fudgingNumSamplesTilLoop * (uint32_t)phaseIncrement + (1 << 23)) >> 24; // Round
		}

		int32_t bytesPerSample = sample->byteDepth * sample->numChannels;

		int32_t newBytePos =
		    guide->getBytePosToStartPlayback(true) - fudgingNumSamplesTilLoop * bytesPerSample * playDirection;

		int32_t startByte = sample->audioDataStartPosBytes;
		if (playDirection != 1) {
			// The actual first sample of the waveform in our given
			// direction, regardless of our elected start-point
			startByte += sample->audioDataLengthBytes - bytesPerSample;
		}

		// If there's actually some waveform where we propose to start, do it!
		if ((newBytePos - startByte) * playDirection >= 0) {}
		else {
			return false; // Shouldn't happen
		}

		bool success = setupNewPlayHead(sample, voiceSample, guide, newBytePos, 0, priorityRating, loopingType);
		if (!success) {
			return false;
		}

		samplesTilHopEnd = 2147483647; // We don't want to do a hop-end

		crossfadeIncrement =
		    (uint32_t)(kMaxSampleValue + fudgingNumSamplesTilLoop) / (uint32_t)fudgingNumSamplesTilLoop; // Round up
		crossfadeProgress = 0;
	}

	// Normal case
	else {

		olderPartReader.interpolationBufferSizeLastTime = 0;

		// The fine-tuning of the first hop length is important for allowing individual drum hits to sound shorter when
		// sped up. We also add a slight random element so that if many AudioClips or other Sounds begin and do
		// time-stretching at the same time, they won't all hit the CPU with their first hop at the exact same time,
		// which would cause a spike
		samplesTilHopEnd = TimeStretch::kDefaultFirstHopLength + ((int8_t)getRandom255() >> 2);

		crossfadeProgress = kMaxSampleValue;
		crossfadeIncrement = 0;

		updateClustersForHopBack(sample, getSamplePos(playDirection), timeStretchRatio, phaseIncrement, playDirection,
		                         priorityRating);
	}

	AudioEngine::logAction("---/");

	return true;
}

void TimeStretcher::reInit(int64_t newSamplePosBig, SamplePlaybackGuide* guide, VoiceSample* voiceSample,
                           Sample* sample, int32_t numChannels, int32_t timeStretchRatio, int32_t phaseIncrement,
                           uint64_t combinedIncrement, int32_t playDirection, LoopType loopingType,
                           int32_t priorityRating) {

	samplePosBig = newSamplePosBig;

	// Not quite sure if these two are necessary...
	// unassignAllReasonsForPercLookahead();
	// unassignAllReasonsForPercCacheClusters();

	// If the newer play-head is still active, we'll have a hop soon, so playback will soon we coming from the start of
	// the waveform again like we want, and we don't have to do anything.
	//
	// Or if the newer play-head is inactive, force a hop now. Is this the best way? Not sure if maybe we wanna instead
	// just do an init() or at least force the new play-head to exactly the start-pos-sample or something?
	if (!playHeadStillActive[PLAY_HEAD_NEWER]) {
		hopEnd(guide, voiceSample, sample, numChannels, timeStretchRatio, phaseIncrement, combinedIncrement,
		       playDirection, loopingType, priorityRating);
	}
}

void TimeStretcher::beenUnassigned() {
	unassignAllReasonsForPercLookahead();
	unassignAllReasonsForPercCacheClusters();
	unassignAllReasonsForHopBack();
	keepClusterForHopRetry(nullptr);
	// we might sometimes want to dealloc the clusters but I'm not sure
	olderPartReader.unassignAllReasons(false);
	if (buffer) {
		delugeDealloc(buffer);
	}
}

void TimeStretcher::unassignAllReasonsForPercLookahead() {
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		if (clustersForPercLookahead[l]) {
			audioFileManager.removeReasonFromCluster(clustersForPercLookahead[l], "E130");
			clustersForPercLookahead[l] = NULL;
		}
	}
}

void TimeStretcher::unassignAllReasonsForPercCacheClusters() {
	for (int32_t l = 0; l < 2; l++) {
		if (percCacheClustersNearby[l]) {
			audioFileManager.removeReasonFromCluster(percCacheClustersNearby[l], "E132");
			percCacheClustersNearby[l] = NULL;
		}
	}
}

void TimeStretcher::unassignAllReasonsForHopBack() {
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		if (clustersForHopBack[l]) {
			audioFileManager.removeReasonFromCluster(clustersForHopBack[l], "E460");
			clustersForHopBack[l] = NULL;
		}
	}
}

// Swaps the reason we hold for a failed hop's Cluster to this one (or none, if nullptr)
void TimeStretcher::keepClusterForHopRetry(Cluster* cluster) {
	if (cluster == clusterForHopRetry) {
		return;
	}
	if (cluster) {
		audioFileManager.addReasonToCluster(cluster);
	}
	if (clusterForHopRetry) {
		audioFileManager.removeReasonFromCluster(clusterForHopRetry, "E461");
	}
	clusterForHopRetry = cluster;
}

const int16_t minHopSizeCoarse[] = {2500, 3000, 3000, 600, 300};
const int16_t minHopSizeFine[] = {
    3000, 3000, 3000, 3000, 3000, 3000, 3000, 3000, // -12, ....
    3000, 2500, 2000, 1500, 1000, 900,  800,  700,  // +0, ....
    600                                             // +12
};

const int16_t maxHopSizeCoarse[] = {5000, 6500, 11000, 4000, 2500};
const int16_t maxHopSizeFine[] = {
    6500,  7000, 8000, 9000, 9500, 9750, 10000, 11000, // -12, ....
    11000, 7500, 8000, 6500, 5000, 4750, 4500,  4250,  // +0, ....
    4000                                               // +12
};

const int16_t crossfadeProportionalCoarse[] = {200, 160, 0, 9, 9};
const int16_t crossfadeProportionalFine[] = {
    160, 140, 125, 110, 90, 70, 50, 20, // -12, ....
    0,   20,  20,  20,  20, 17, 14, 11, // +0, ....
    9                                   // +12
};

const int16_t crossfadeAbsoluteCoarse[] = {10, 10, 60, 40, 20};
const int16_t crossfadeAbsoluteFine[] = {
    10, 10, 10, 10, 10, 10, 10, 170, // -12, ....
    60, 90, 20, 30, 40, 40, 40, 40,  // +0, ....
    40                               // +12
};

const int16_t randomCoarse[] = {85, 120, 0, 0, 0};
const int16_t randomFine[] = {
    120, 95, 70, 45, 20, 15, 10, 10, // -12, ....
    0,   0,  0,  0,  0,  0,  0,  0,  // +0, ....
    0                                // +12
};

// Enhanced WSOLA (HQ) mode tables: tighter grains (no 250 ms echo), smooth non-overflowing
// raised-cosine crossfade ratios (strictly <= 120), and minimal jitter thanks to true stereo NCC.
const int16_t minHopSizeHqCoarse[] = {1600, 2000, 2600, 1000, 500};
const int16_t minHopSizeHqFine[] = {
    2000, 2100, 2200, 2300, 2400, 2500, 2600, 2600, // -12 .. -1.5
    2600, 2400, 2100, 1800, 1500, 1350, 1200, 1100, // +0  .. +10.5
    1000                                             // +12
};

const int16_t maxHopSizeHqCoarse[] = {3600, 4400, 6600, 2800, 1600};
const int16_t maxHopSizeHqFine[] = {
    4400, 4600, 4900, 5200, 5500, 5800, 6200, 6400, // -12 .. -1.5
    6600, 5600, 4900, 4300, 3800, 3500, 3250, 3000, // +0  .. +10.5
    2800                                             // +12
};

const int16_t crossfadeProportionalHqCoarse[] = {120, 115, 70, 50, 40};
const int16_t crossfadeProportionalHqFine[] = {
    115, 112, 108, 104, 98, 92, 84, 76, // -12 .. -1.5
    70,  72,  68,  64,  60, 57, 54, 52, // +0  .. +10.5
    50                                  // +12
};

const int16_t crossfadeAbsoluteHqCoarse[] = {64, 64, 80, 48, 32};
const int16_t crossfadeAbsoluteHqFine[] = {
    64, 64, 64, 64, 68, 72, 76, 80, // -12 .. -1.5
    80, 76, 72, 68, 64, 60, 56, 52, // +0  .. +10.5
    48                               // +12
};

const int16_t randomHqCoarse[] = {28, 24, 0, 0, 0};
const int16_t randomHqFine[] = {
    24, 20, 16, 12, 8, 6, 4, 2, // -12 .. -1.5
    0,  0,  0,  0,  0, 0, 0, 0, // +0  .. +10.5
    0                           // +12
};

/*
const int16_t lookaheadCoarse[] = {1100, 1000, 1000, 0, 0};
const int16_t lookaheadFine[] = {
        1000, 1000, 1000, 1000, 1000, 850, 700, 700, // -12, ....
        1000, 1200, 0, 0, 0, 0, 0, 0, // +0, ....
        0 // +12
};
*/

namespace {
// How long hops can be and how they crossfade, depending on the time-stretch speed
struct HopParams {
	int32_t minBeamWidth; // Not pixellated
	int32_t maxBeamWidth; // Not pixellated
	int32_t crossfadeProportional;
	int32_t crossfadeAbsolute;
	int32_t randomElement;
};

HopParams getHopParams(int32_t timeStretchRatio, bool hq) {
	int32_t speedLog = quickLog(timeStretchRatio);

	HopParams params;

	// Neutral is (832 << 20). Each octave is a (32 << 20)

	// If within +/- 1 octave...
	if (speedLog >= (800 << 20) && speedLog < (864 << 20)) {
		int32_t position = speedLog - (800 << 20);

		const int16_t* minTbl = hq ? minHopSizeHqFine : minHopSizeFine;
		const int16_t* maxTbl = hq ? maxHopSizeHqFine : maxHopSizeFine;
		const int16_t* xfPropTbl = hq ? crossfadeProportionalHqFine : crossfadeProportionalFine;
		const int16_t* xfAbsTbl = hq ? crossfadeAbsoluteHqFine : crossfadeAbsoluteFine;
		const int16_t* randTbl = hq ? randomHqFine : randomFine;

		params.minBeamWidth = interpolateTableSigned(position, 26, minTbl, 4) >> 16;
		params.maxBeamWidth = interpolateTableSigned(position, 26, maxTbl, 4) >> 16;
		params.crossfadeProportional = interpolateTableSigned(position, 26, xfPropTbl, 4) << 8;
		params.crossfadeAbsolute = interpolateTableSigned(position, 26, xfAbsTbl, 4) >> 16;
		params.randomElement = interpolateTableSigned(position, 26, randTbl, 4);
	}

	// Or if outside of that...
	else {
		if (speedLog > (896 << 20)) {
			speedLog = (896 << 20);
		}
		else if (speedLog < (768 << 20)) {
			speedLog = (768 << 20);
		}

		int32_t position = speedLog - (768 << 20);

		// interpolateTableSigned reads table[whichValue] AND table[whichValue + 1], with whichValue = position >> 25.
		// The coarse tables have 5 entries (indices 0..4), so position must stay strictly below 2^27.
		if (position >= (128 << 20)) {
			position = (128 << 20) - 1;
		}

		const int16_t* minTbl = hq ? minHopSizeHqCoarse : minHopSizeCoarse;
		const int16_t* maxTbl = hq ? maxHopSizeHqCoarse : maxHopSizeCoarse;
		const int16_t* xfPropTbl = hq ? crossfadeProportionalHqCoarse : crossfadeProportionalCoarse;
		const int16_t* xfAbsTbl = hq ? crossfadeAbsoluteHqCoarse : crossfadeAbsoluteCoarse;
		const int16_t* randTbl = hq ? randomHqCoarse : randomCoarse;

		params.minBeamWidth = interpolateTableSigned(position, 27, minTbl, 2) >> 16;
		params.maxBeamWidth = interpolateTableSigned(position, 27, maxTbl, 2) >> 16;
		params.crossfadeProportional = interpolateTableSigned(position, 27, xfPropTbl, 2) << 8;
		params.crossfadeAbsolute = interpolateTableSigned(position, 27, xfAbsTbl, 2) >> 16;
		params.randomElement = interpolateTableSigned(position, 27, randTbl, 2);
	}

	return params;
}

// Static BSS scratch buffers for HQ Enhanced WSOLA (single-threaded audio routine, 0 stack, 0 heap)
constexpr int32_t kHqNccWin = 256;
constexpr int32_t kHqDecimShift = 2;
constexpr int32_t kHqCoarseWin = kHqNccWin >> kHqDecimShift; // 64
constexpr int32_t kHqMaxLag = 512;                           // ±512 samples (tracks down to 43 Hz)
constexpr int32_t kHqCandMax = kHqNccWin + 2 * kHqMaxLag;    // 1280
constexpr int32_t kHqCandDecimMax = kHqCandMax >> kHqDecimShift;
constexpr int32_t kHqOnsetHalfWin = 64;
constexpr int32_t kHqOnsetWin = kHqOnsetHalfWin * 2; // 128 samples (~2.9 ms)

alignas(16) int16_t sHqRef[2][kHqNccWin];
alignas(16) int16_t sHqCand[2][kHqCandMax];
alignas(16) int16_t sHqRefDecim[2][kHqCoarseWin];
alignas(16) int16_t sHqCandDecim[2][kHqCandDecimMax];

// Reads `count` samples starting at sample index `startSample`, stepping by `playDirection` (+1 or -1),
// scaled to 13-bit signed [-4096, +4095] so 256-tap NEON int32x4_t MACs cannot overflow.
bool readScaledInt16Block(Sample* sample, int32_t startSample, int32_t count, int32_t playDirection,
                          int32_t numChannels, int16_t* __restrict__ dstL, int16_t* __restrict__ dstR) {
	if (count <= 0) {
		return false;
	}
	int32_t endSample = startSample + (count - 1) * playDirection;
	if (startSample < 0 || startSample >= (int32_t)sample->lengthInSamples || endSample < 0
	    || endSample >= (int32_t)sample->lengthInSamples) {
		return false;
	}

	const int32_t byteDepth = sample->byteDepth;
	const int32_t bytesPerSample = byteDepth * numChannels;
	const int32_t step = bytesPerSample * playDirection;
	const int32_t clusterSize = audioFileManager.clusterSize;
	const int32_t clusterMask = clusterSize - 1;
	const int32_t clusterMag = audioFileManager.clusterSizeMagnitude;
	const int32_t mask = sample->bitMask;

	int32_t readByte = sample->audioDataStartPosBytes + startSample * bytesPerSample;
	int32_t remaining = count;

	while (remaining > 0) {
		int32_t whichCluster = readByte >> clusterMag;
		Cluster* cluster = sample->clusters.getElement(whichCluster)->cluster;
		if (!cluster || !cluster->loaded) {
			return false;
		}

		int32_t bytePosWithinCluster = readByte & clusterMask;
		int32_t bytesLeftThisCluster = (playDirection == -1)
		                                   ? (bytePosWithinCluster + bytesPerSample)
		                                   : (clusterSize - bytePosWithinCluster + bytesPerSample - 1);

		int32_t n = remaining;
		if (n * bytesPerSample > bytesLeftThisCluster) {
			n = (uint32_t)bytesLeftThisCluster / (uint8_t)bytesPerSample;
			if (n <= 0) {
				return false;
			}
		}

		char const* __restrict__ p = &cluster->data[bytePosWithinCluster] - 4 + byteDepth;
		if (numChannels == 2) {
			for (int32_t i = 0; i < n; i++) {
				*dstL++ = static_cast<int16_t>((*(int32_t const*)p & mask) >> 19);
				*dstR++ = static_cast<int16_t>((*(int32_t const*)(p + byteDepth) & mask) >> 19);
				p += step;
			}
		}
		else {
			for (int32_t i = 0; i < n; i++) {
				*dstL++ = static_cast<int16_t>((*(int32_t const*)p & mask) >> 19);
				p += step;
			}
		}

		readByte += step * n;
		remaining -= n;
	}
	return true;
}

#if defined(__ARM_NEON)
inline void dotAndEnergyNeon(int16_t const* __restrict__ a, int16_t const* __restrict__ b, int32_t len,
                             int64_t& dotOut, int64_t& energyBOut) {
	int32x4_t accDotLo = vdupq_n_s32(0);
	int32x4_t accDotHi = vdupq_n_s32(0);
	int32x4_t accEnLo = vdupq_n_s32(0);
	int32x4_t accEnHi = vdupq_n_s32(0);

	// len is a multiple of 8 (64 coarse, 256 fine); values are in [-4096, +4095],
	// so 32 MACs per lane stay strictly below 5.37e8 (combined 1.07e9 < INT32_MAX).
	for (int32_t i = 0; i < len; i += 8) {
		int16x8_t va = vld1q_s16(a + i);
		int16x8_t vb = vld1q_s16(b + i);
		int16x4_t vaLo = vget_low_s16(va);
		int16x4_t vaHi = vget_high_s16(va);
		int16x4_t vbLo = vget_low_s16(vb);
		int16x4_t vbHi = vget_high_s16(vb);

		accDotLo = vmlal_s16(accDotLo, vaLo, vbLo);
		accDotHi = vmlal_s16(accDotHi, vaHi, vbHi);
		accEnLo = vmlal_s16(accEnLo, vbLo, vbLo);
		accEnHi = vmlal_s16(accEnHi, vbHi, vbHi);
	}

	int64x2_t sumDot64 = vpaddlq_s32(vaddq_s32(accDotLo, accDotHi));
	int64x2_t sumEn64 = vpaddlq_s32(vaddq_s32(accEnLo, accEnHi));
	dotOut += vgetq_lane_s64(sumDot64, 0) + vgetq_lane_s64(sumDot64, 1);
	energyBOut += vgetq_lane_s64(sumEn64, 0) + vgetq_lane_s64(sumEn64, 1);
}
#else
inline void dotAndEnergyNeon(int16_t const* __restrict__ a, int16_t const* __restrict__ b, int32_t len,
                             int64_t& dotOut, int64_t& energyBOut) {
	int64_t d = 0;
	int64_t e = 0;
	for (int32_t i = 0; i < len; i++) {
		int32_t av = a[i];
		int32_t bv = b[i];
		d += av * bv;
		e += bv * bv;
	}
	dotOut += d;
	energyBOut += e;
}
#endif

// Measures positive broadband + high-frequency onset energy at `centerSample` so splices avoid attacks
// (kicks, snares, plucks, consonants) while allowing quiet decays and steady sustains.
bool measureOnsetCost(Sample* sample, int32_t centerSample, int32_t playDirection, int32_t numChannels,
                      int32_t& outCost) {
	int32_t startSample = centerSample - kHqOnsetHalfWin * playDirection;
	if (!readScaledInt16Block(sample, startSample, kHqOnsetWin, playDirection, numChannels, sHqRef[0], sHqRef[1])) {
		return false;
	}

	int32_t eBefore = 0;
	int32_t eAfter = 0;
	int32_t hfBefore = 0;
	int32_t hfAfter = 0;

	for (int32_t ch = 0; ch < numChannels; ch++) {
		int16_t const* __restrict__ buf = sHqRef[ch];
		int32_t prev = buf[0];
		eBefore += std::abs(prev);
		for (int32_t i = 1; i < kHqOnsetHalfWin; i++) {
			int32_t v = buf[i];
			eBefore += std::abs(v);
			hfBefore += std::abs(v - prev);
			prev = v;
		}
		prev = buf[kHqOnsetHalfWin];
		eAfter += std::abs(prev);
		for (int32_t i = kHqOnsetHalfWin + 1; i < kHqOnsetWin; i++) {
			int32_t v = buf[i];
			eAfter += std::abs(v);
			hfAfter += std::abs(v - prev);
			prev = v;
		}
	}

	int32_t posEnergyJump = std::max<int32_t>(0, eAfter - eBefore);
	int32_t posHfJump = std::max<int32_t>(0, hfAfter - hfBefore);
	outCost = posEnergyJump + posHfJump + (eAfter >> 3);
	return true;
}

int32_t selectHqBeamWidth(Sample* sample, int64_t samplePos, int32_t minBeamWidth, int32_t maxBeamWidth,
                          int32_t timeStretchRatio, int32_t playDirection, int32_t numChannels) {
	if (maxBeamWidth <= minBeamWidth) {
		return minBeamWidth;
	}

	constexpr int32_t kNumSteps = 12; // 13 candidates (i = 0..12, midpoint at i = 6)
	int32_t bestBeamWidth = (minBeamWidth + maxBeamWidth) >> 1;
	int32_t bestCost = 2147483647;
	bool foundAny = false;
	int32_t span = maxBeamWidth - minBeamWidth;

	for (int32_t i = 0; i <= kNumSteps; i++) {
		int32_t beamWidthNow = minBeamWidth + (int32_t)(((int64_t)span * i) / kNumSteps);
		int32_t beamBackEdge =
		    (int32_t)samplePos
		    + (int32_t)(((int64_t)beamWidthNow * (timeStretchRatio - kMaxSampleValue)) >> 25) * playDirection;
		int32_t beamFrontEdge =
		    (int32_t)samplePos
		    + (int32_t)(((uint64_t)beamWidthNow * (timeStretchRatio + kMaxSampleValue)) >> 25) * playDirection;

		int32_t costBack = 0;
		if (!measureOnsetCost(sample, beamBackEdge, playDirection, numChannels, costBack)) {
			continue;
		}

		int32_t costFront = costBack;
		measureOnsetCost(sample, beamFrontEdge, playDirection, numChannels, costFront);

		// Prefer avoiding attacks at the immediate splice (2x weight) and grain end (1x weight),
		// with a tiny midpoint tie-breaker for steady tones / silence.
		int32_t totalCost = costBack * 2 + costFront + std::abs(i - (kNumSteps >> 1));
		if (!foundAny || totalCost < bestCost) {
			bestCost = totalCost;
			bestBeamWidth = beamWidthNow;
			foundAny = true;
		}
	}

	return bestBeamWidth;
}

// 2-stage coarse-to-fine joint stereo Normalized Cross-Correlation (NCC) with parabolic sub-sample refinement.
bool alignPhaseHq(Sample* sample, int32_t oldHeadBytePos, int32_t newHeadBytePos, int32_t crossfadeLengthSamplesSource,
                  int32_t samplesTilHopEnd, int32_t phaseIncrement, int32_t playDirection, int32_t numChannels,
                  int32_t olderOscPos, int32_t& outBestOffsetBytes, int32_t& outAdditionalOscPos,
                  int16_t& outCorrelationQ15) {
	if (oldHeadBytePos < (int32_t)sample->audioDataStartPosBytes
	    || newHeadBytePos < (int32_t)sample->audioDataStartPosBytes) {
		return false;
	}

	const int32_t bytesPerSample = sample->byteDepth * numChannels;
	const int32_t oldSamplePos = (uint32_t)(oldHeadBytePos - sample->audioDataStartPosBytes) / (uint8_t)bytesPerSample;
	const int32_t newSamplePos = (uint32_t)(newHeadBytePos - sample->audioDataStartPosBytes) / (uint8_t)bytesPerSample;
	const int32_t halfXf = crossfadeLengthSamplesSource >> 1;
	const int32_t oldMidSample = oldSamplePos + halfXf * playDirection;
	const int32_t newMidSample = newSamplePos + halfXf * playDirection;
	constexpr int32_t kHalfWin = kHqNccWin >> 1;

	const int32_t refStartSample = oldMidSample - kHalfWin * playDirection;
	if (!readScaledInt16Block(sample, refStartSample, kHqNccWin, playDirection, numChannels, sHqRef[0], sHqRef[1])) {
		return false;
	}

	int64_t eRef = 0;
	int64_t unusedDot = 0;
	dotAndEnergyNeon(sHqRef[0], sHqRef[0], kHqNccWin, unusedDot, eRef);
	if (numChannels == 2) {
		dotAndEnergyNeon(sHqRef[1], sHqRef[1], kHqNccWin, unusedDot, eRef);
	}
	if (eRef < 64) {
		outBestOffsetBytes = 0;
		outAdditionalOscPos = 0;
		outCorrelationQ15 = 32767;
		return true;
	}

	int32_t rateLimit = std::min<int32_t>(kHqMaxLag, ((int32_t)sample->sampleRate / 43) >> 1);
	int32_t hopLimit = std::max<int32_t>(64, (int32_t)(((int64_t)samplesTilHopEnd * (uint32_t)phaseIncrement) >> 26));
	int32_t maxLag = std::clamp<int32_t>(std::min(rateLimit, hopLimit), 1, kHqMaxLag);

	const int32_t baseSample = newMidSample - kHalfWin * playDirection;
	const int32_t lenSamples = (int32_t)sample->lengthInSamples;
	int32_t minLag, maxLagActual;
	if (playDirection == 1) {
		minLag = std::max<int32_t>(-maxLag, std::max<int32_t>(-baseSample, -newSamplePos));
		maxLagActual =
		    std::min<int32_t>(maxLag, std::min<int32_t>(lenSamples - kHqNccWin - baseSample, lenSamples - 1 - newSamplePos));
	}
	else {
		const int32_t lastIdx = lenSamples - 1;
		minLag = std::max<int32_t>(-maxLag, std::max<int32_t>(baseSample - lastIdx, newSamplePos - lastIdx));
		maxLagActual = std::min<int32_t>(maxLag, std::min<int32_t>(baseSample - (kHqNccWin - 1), newSamplePos));
	}

	if (minLag > maxLagActual) {
		return false;
	}

	const int32_t maxFineIdx = maxLagActual - minLag;
	const int32_t totalCandSamples = maxFineIdx + kHqNccWin;
	const int32_t candStartSample = baseSample + minLag * playDirection;
	if (!readScaledInt16Block(sample, candStartSample, totalCandSamples, playDirection, numChannels, sHqCand[0],
	                          sHqCand[1])) {
		return false;
	}

	const float invMaxLag = 1.0f / static_cast<float>(std::max<int32_t>(1, maxLag));
	const float eRefF = static_cast<float>(eRef);

	auto evalFine = [&](int32_t idx, float& outR) -> float {
		int64_t dot = 0;
		int64_t eCand = 0;
		dotAndEnergyNeon(sHqRef[0], &sHqCand[0][idx], kHqNccWin, dot, eCand);
		if (numChannels == 2) {
			dotAndEnergyNeon(sHqRef[1], &sHqCand[1][idx], kHqNccWin, dot, eCand);
		}
		if (eCand < 64) {
			outR = 0.0f;
			return -2.0f;
		}
		float r = static_cast<float>(dot) / std::sqrt(eRefF * static_cast<float>(eCand));
		outR = r;
		int32_t lag = idx + minLag;
		return r - 0.02f * std::fabs(static_cast<float>(lag)) * invMaxLag;
	};

	int32_t bestIdx = std::clamp<int32_t>(-minLag, 0, maxFineIdx);
	float bestR = 0.0f;
	float bestScore = evalFine(bestIdx, bestR);

	auto testFineRange = [&](int32_t lo, int32_t hi) {
		lo = std::max<int32_t>(0, lo);
		hi = std::min<int32_t>(maxFineIdx, hi);
		for (int32_t idx = lo; idx <= hi; idx++) {
			float r = 0.0f;
			float sc = evalFine(idx, r);
			if (sc > bestScore) {
				bestScore = sc;
				bestR = r;
				bestIdx = idx;
			}
		}
	};

	const int32_t candDecimLen = totalCandSamples >> kHqDecimShift;
	const int32_t numCoarseLags = candDecimLen - kHqCoarseWin + 1;

	if (maxFineIdx <= 32 || numCoarseLags <= 4) {
		// Small search window: exact full-resolution scan directly
		testFineRange(0, maxFineIdx);
	}
	else {
		// 4x boxcar anti-aliased decimation
		for (int32_t ch = 0; ch < numChannels; ch++) {
			int16_t const* __restrict__ src = sHqRef[ch];
			int16_t* __restrict__ dst = sHqRefDecim[ch];
			for (int32_t j = 0; j < kHqCoarseWin; j++) {
				int32_t k = j << 2;
				dst[j] = static_cast<int16_t>((src[k] + src[k + 1] + src[k + 2] + src[k + 3]) >> 2);
			}

			src = sHqCand[ch];
			dst = sHqCandDecim[ch];
			for (int32_t j = 0; j < candDecimLen; j++) {
				int32_t k = j << 2;
				dst[j] = static_cast<int16_t>((src[k] + src[k + 1] + src[k + 2] + src[k + 3]) >> 2);
			}
		}

		int64_t eRefCoarse = 0;
		unusedDot = 0;
		dotAndEnergyNeon(sHqRefDecim[0], sHqRefDecim[0], kHqCoarseWin, unusedDot, eRefCoarse);
		if (numChannels == 2) {
			dotAndEnergyNeon(sHqRefDecim[1], sHqRefDecim[1], kHqCoarseWin, unusedDot, eRefCoarse);
		}

		if (eRefCoarse < (eRef >> 6) || eRefCoarse < 16) {
			// Signal is predominantly high-frequency (period < 16 samples): search full-res locally around lag 0
			int32_t centerIdx = std::clamp<int32_t>(-minLag, 0, maxFineIdx);
			testFineRange(centerIdx - 24, centerIdx + 24);
		}
		else {
			const float eRefCoarseF = static_cast<float>(eRefCoarse);
			int32_t bestCoarse1 = -1;
			float bestScore1 = -1e9f;
			int32_t bestCoarse2 = -1;
			float bestScore2 = -1e9f;

			// Stage 1: scan ALL coarse lags (no premature zero-crossing abort), keeping top 2 separated peaks
			for (int32_t c = 0; c < numCoarseLags; c++) {
				int64_t dot = 0;
				int64_t eCand = 0;
				dotAndEnergyNeon(sHqRefDecim[0], &sHqCandDecim[0][c], kHqCoarseWin, dot, eCand);
				if (numChannels == 2) {
					dotAndEnergyNeon(sHqRefDecim[1], &sHqCandDecim[1][c], kHqCoarseWin, dot, eCand);
				}
				if (eCand < 16) {
					continue;
				}
				float r = static_cast<float>(dot) / std::sqrt(eRefCoarseF * static_cast<float>(eCand));
				int32_t lagApprox = (c << kHqDecimShift) + minLag;
				float sc = r - 0.02f * std::fabs(static_cast<float>(lagApprox)) * invMaxLag;

				if (sc > bestScore1) {
					if (bestCoarse1 >= 0 && std::abs(c - bestCoarse1) >= 4 && bestScore1 > bestScore2) {
						bestCoarse2 = bestCoarse1;
						bestScore2 = bestScore1;
					}
					bestCoarse1 = c;
					bestScore1 = sc;
				}
				else if ((bestCoarse1 < 0 || std::abs(c - bestCoarse1) >= 4) && sc > bestScore2) {
					bestCoarse2 = c;
					bestScore2 = sc;
				}
			}

			// Stage 2: refine full 1-sample resolution (±5 samples) around top 2 coarse peaks
			if (bestCoarse1 >= 0) {
				int32_t c1 = bestCoarse1 << kHqDecimShift;
				testFineRange(c1 - 5, c1 + 5);
			}
			if (bestCoarse2 >= 0) {
				int32_t c2 = bestCoarse2 << kHqDecimShift;
				testFineRange(c2 - 5, c2 + 5);
			}
		}
	}

	int32_t bestLag = bestIdx + minLag;
	int32_t addOsc = 0;

	if (phaseIncrement != kMaxSampleValue) {
		float delta = 0.0f;
		if (bestIdx > 0 && bestIdx < maxFineIdx) {
			float rPrev = 0.0f;
			float rNext = 0.0f;
			evalFine(bestIdx - 1, rPrev);
			evalFine(bestIdx + 1, rNext);
			float denomPar = rPrev - 2.0f * bestR + rNext;
			if (denomPar < -1e-6f) {
				delta = std::clamp(0.5f * (rPrev - rNext) / denomPar, -0.5f, 0.5f);
			}
		}

		int32_t fracPos = static_cast<int32_t>(std::lround(delta * static_cast<float>(kMaxSampleValue))) + olderOscPos;
		if (fracPos < 0) {
			if (bestLag > minLag) {
				fracPos += kMaxSampleValue;
				bestLag -= 1;
			}
			else {
				fracPos = 0;
			}
		}
		else if (fracPos >= kMaxSampleValue) {
			if (bestLag < maxLagActual) {
				fracPos -= kMaxSampleValue;
				bestLag += 1;
			}
			else {
				fracPos = kMaxSampleValue - 1;
			}
		}
		addOsc = fracPos;
	}

	outBestOffsetBytes = bestLag * bytesPerSample * playDirection;
	outAdditionalOscPos = addOsc;
	outCorrelationQ15 = static_cast<int16_t>(std::lround(std::clamp(bestR, 0.0f, 1.0f) * 32767.0f));
	return true;
}
} // namespace

// Returns false if sound needs to cut due to a load error or similar
bool TimeStretcher::hopEnd(SamplePlaybackGuide* guide, VoiceSample* voiceSample, Sample* sample, int32_t numChannels,
                           int32_t timeStretchRatio, int32_t phaseIncrement, uint64_t combinedIncrement,
                           int32_t playDirection, LoopType loopingType, int32_t priorityRating) {

	AudioEngine::logAction("hopEnd");

#if ALPHA_OR_BETA_VERSION
	// Trying to track down Steven's E133 - percCacheClusterNearby pointing to things with no reasons left
	for (int32_t l = 0; l < 2; l++) {
		if (percCacheClustersNearby[l] && !percCacheClustersNearby[l]->numReasonsToBeLoaded) {
			FREEZE_WITH_ERROR("i036");
		}
	}
#endif

	/*
	if (numTimesMissedHop) {
	    D_PRINTLN("missed  %d", numTimesMissedHop);
	}
	*/

	AudioEngine::numHopsEndedThisRoutineCall++;

	numTimesMissedHop = 0;
	AudioEngine::logAction("bypassing culling in timestretcher");
	AudioEngine::bypassCulling = true; // This is kinda dangerous, but I think it should kinda be ok...

#if MEASURE_HOP_END_PERFORMANCE
	uint16_t startTime = MTU2.TCNT_0;
#endif

	int32_t reversed = (playDirection == 1) ? 0 : 1;

	int32_t byteDepth = sample->byteDepth;
	int32_t bytesPerSample = byteDepth * numChannels;

	int32_t oldHeadBytePos;

	// D_PRINTLN("");
	// D_PRINTLN("hopEnd ------");

	olderHeadReadingFromBuffer = false;
	oldHeadBytePos = voiceSample->getPlayByteLowLevel(sample, guide, true);
	olderPartReader.cloneFrom(voiceSample, true); // Steals all reasons from the VoiceSample
	playHeadStillActive[PLAY_HEAD_OLDER] = playHeadStillActive[PLAY_HEAD_NEWER];
	playHeadStillActive[PLAY_HEAD_NEWER] = true;
	hasLoopedBackIntoPreMargin = false; // Might get set to true below

	int32_t maxHopLength = 2147483647;

	int64_t samplePos;

	// If guide is synced to the actual sequence's ticks, we can peeeerfectly get the pos we want.
	// Note: slight imperfection but it should be fine - if an AudioClip has had its position "resumed" to somewhere
	// else due to a <>+play, it could still have its envelope fading out, yet now also be doingLateStart, meaning we're
	// still rendering its old position, but now this new hop is going to start from the new, resume()d current
	// play-pos. Should be fine and if anything should sound not bad... but maybe beware? Should we refuse to do a new
	// hop, or to make this call to guide->getSyncedNumSamplesIn(), if an AudioClip is fading/releasing out?
	if (guide->sequenceSyncLengthTicks && playbackHandler.isEitherClockActive()) {
		uint64_t numSamplesIn = guide->getSyncedNumSamplesIn();

		uint64_t startSample = (uint32_t)(guide->startPlaybackAtByte - sample->audioDataStartPosBytes)
		                       / (uint8_t)(sample->numChannels * sample->byteDepth);

		samplePos = startSample + numSamplesIn * playDirection;
		// There should be no risk of that passing the end of the sample zone I think...

		samplePosBig = (uint64_t)samplePos << 24;
	}

	// Otherwise, just look at our own sorta running record of the current pos
	else {
		samplePos = getSamplePos(playDirection);
	}

	crossfadeCorrelationQ15 = 32767;
	auto [minBeamWidth, maxBeamWidth, crossfadeProportional, crossfadeAbsolute, randomElement] =
	    getHopParams(timeStretchRatio, hqMode);

	D_PRINTLN("maxBeamWidth:  %d", maxBeamWidth);

	/*
	minBeamWidth = storageManager.devVarA * 10;
	maxBeamWidth = storageManager.devVarB * 100;
	crossfadeProportional = storageManager.devVarC << 24;
	crossfadeAbsolute = storageManager.devVarD;
	randomElement = storageManager.devVarF << 16;
*/

	// Apply random element
#if !MEASURE_HOP_END_PERFORMANCE
	minBeamWidth +=
	    (multiply_32x32_rshift32(minBeamWidth, multiply_32x32_rshift32(getNoise(), randomElement << 8)) << 2);
#endif

	int32_t newHeadBytePos;
	uint32_t crossfadeLengthSamples;

	int32_t additionalOscPos = 0;

	// A hop can reach back before the start marker. Nothing but clustersForHopBack loads the audio there, so if that
	// hasn't happened in time, start the new play-head at the marker instead, rather than failing to start it at all
	auto clampToStartIfNotLoaded = [&]() {
		if ((int32_t)(newHeadBytePos - guide->startPlaybackAtByte) * playDirection < 0) {
			Cluster* cluster =
			    sample->clusters.getElement(newHeadBytePos >> audioFileManager.clusterSizeMagnitude)->cluster;
			if (!cluster || !cluster->loaded) {
				newHeadBytePos = guide->startPlaybackAtByte;
			}
		}
	};

	int32_t waveformStartByte = sample->audioDataStartPosBytes;
	if (playDirection != 1) {
		// The actual first sample of the waveform in our given
		// direction, regardless of our elected start-point
		waveformStartByte += sample->audioDataLengthBytes - bytesPerSample;
	}

	// If this is for some looping piece of audio (possibly an AudioClip, but also a looping instrument sample or
	// something, see if we want to place our next hop in the pre-margin. Remember, for AudioClips which are not going
	// to loop another time (determined by currentPlaybackMode->willClipLoopAtEnd()), this will be set as false. That
	// check is done in AudioClip::render()
	if (loopingType == LoopType::TIMESTRETCHER_LEVEL_IF_ACTIVE) {

		// First, check whether there's any pre-margin at all

		int32_t numBytesOfPreMarginAvailable =
		    (int32_t)(guide->getBytePosToStartPlayback(true) - waveformStartByte) * playDirection;

		if (numBytesOfPreMarginAvailable > 0) {

			// This will refer to the loop point - not the actual end of the waveform
			uint32_t loopEndSample = (uint32_t)(guide->getBytePosToEndOrLoopPlayback() - sample->audioDataStartPosBytes)
			                         / (uint8_t)(sample->numChannels * sample->byteDepth);

			int32_t sourceSamplesTilLoop = (int32_t)(loopEndSample - samplePos) * playDirection;

			if (sourceSamplesTilLoop >= 0) { // This can fail for an AudioClip if we've just stopped playback

				int32_t outputSamplesTilLoop =
				    (((uint64_t)sourceSamplesTilLoop << 24) + (combinedIncrement >> 1)) / combinedIncrement; // Round

				// If we're right near the end and it's time to do a crossfade...
				if (outputSamplesTilLoop < kAntiClickCrossfadeLength) {

					int32_t numSamplesIntoPreMarginToStartSource = outputSamplesTilLoop;
					if (phaseIncrement != kMaxSampleValue) {
						// Round
						numSamplesIntoPreMarginToStartSource =
						    (((uint64_t)sourceSamplesTilLoop << 24) + (timeStretchRatio >> 1)) / timeStretchRatio;
					}

					newHeadBytePos = guide->getBytePosToStartPlayback(true)
					                 - numSamplesIntoPreMarginToStartSource * bytesPerSample * playDirection;

					// If there's actually some waveform where we propose to start, do it!
					if ((int32_t)(newHeadBytePos - waveformStartByte) * playDirection >= 0) {

						// Note: we don't check that the relevant cluster has loaded. I think nothing too bad will
						// happen if it's not...

						crossfadeLengthSamples = std::max(outputSamplesTilLoop, 10_i32); // Min crossfade length

						// Bigger sounds bad. Need to make smaller to match similarly resulting deduction which happens
						// in the "normal" case
						samplesTilHopEnd = minBeamWidth >> 2;
						samplesTilHopEnd = std::max<int64_t>(samplesTilHopEnd, crossfadeLengthSamples);

						crossfadeIncrement = (uint32_t)(16777215 + crossfadeLengthSamples)
						                     / (uint32_t)crossfadeLengthSamples; // Round up
						crossfadeProgress = 0;

						hasLoopedBackIntoPreMargin = true;

						D_PRINTLN("did special crossfade of length  %d", crossfadeLengthSamples);

						// If there's a cache, we can't move a bit sideways to phase-align,
						// cos our new play-head needs to remain perfectly aligned with the start of the cache.
						if (voiceSample->cache) {
							goto skipSearch;

							// Otherwise, if no cache, we totally do want to do that.
						}
						else {
							goto skipPercStuff;
						}
					}
				}

				// Otherwise, just make sure we come back not long after the ideal time to do a crossfade back to before
				// the start
				else {
					maxHopLength = outputSamplesTilLoop - kAntiClickCrossfadeLength + 32;
				}
			}
		}
		else {
			// D_PRINTLN("TimeStretcher sees there's no pre-margin");
		}
	}

	{
		// Apply repitching
		minBeamWidth = ((uint64_t)(uint32_t)minBeamWidth * phaseIncrement) >> 24;
		maxBeamWidth = ((uint64_t)(uint32_t)maxBeamWidth * phaseIncrement) >> 24;

		int32_t bestBeamWidth = (minBeamWidth + maxBeamWidth) >> 1;

		if (hqMode) {
			bestBeamWidth = selectHqBeamWidth(sample, samplePos, minBeamWidth, maxBeamWidth, timeStretchRatio,
			                                  playDirection, numChannels);
		}
		else {
			int32_t beamPosAtTop = samplePos >> kPercBufferReductionMagnitude; // Pixellated

			int32_t earliestPixellatedPos, latestPixellatedPos;
			uint8_t* percCache = sample->prepareToReadPercCache(beamPosAtTop, playDirection, &earliestPixellatedPos,
			                                                    &latestPixellatedPos);

			if (percCache) {

				int32_t furthestBackSearched = beamPosAtTop;
				int32_t furthestForwardSearched = beamPosAtTop;

				int32_t totalPercussiveness = 0;
				int32_t bestTotal = 0;
				int32_t bestPixellatedBeamWidth = 1;

				for (uint32_t beamWidthNow = minBeamWidth; beamWidthNow < maxBeamWidth;
				     beamWidthNow += kPercBufferReductionSize) {

					int32_t beamBackEdge = beamPosAtTop
					                       + (int32_t)(((int64_t)beamWidthNow * (timeStretchRatio - kMaxSampleValue))
					                                   >> (25 + kPercBufferReductionMagnitude))
					                             * playDirection;
					int32_t beamFrontEdge = beamPosAtTop
					                        + (int32_t)(((uint64_t)beamWidthNow * (timeStretchRatio + kMaxSampleValue))
					                                    >> (25 + kPercBufferReductionMagnitude))
					                              * playDirection;

					int32_t pixellatedBeamWidth = (beamFrontEdge - beamBackEdge) * playDirection;
					if (pixellatedBeamWidth) { // It might be zero near the start

						if ((beamFrontEdge - latestPixellatedPos) * playDirection > 0) {
							// D_PRINTLN("hit front edge");
							break;
						}
						if ((beamBackEdge - earliestPixellatedPos) * playDirection < 0) {
							// D_PRINTLN("hit back edge");
							break;
						}

						while ((beamFrontEdge - furthestForwardSearched) * playDirection > 0) {
							int32_t percHere = percCache[furthestForwardSearched];
							totalPercussiveness += percHere;
							furthestForwardSearched += playDirection;
						}

						while ((beamBackEdge - furthestBackSearched) * playDirection > 0) {
							int32_t percHere = percCache[furthestBackSearched];
							totalPercussiveness -= percHere;
							furthestBackSearched += playDirection;
						}

						while ((beamBackEdge - furthestBackSearched) * playDirection < 0) {
							furthestBackSearched -= playDirection; // Yes, do the decrement before reading in this one case
							int32_t percHere = percCache[furthestBackSearched];
							totalPercussiveness += percHere;
						}

						// If our current average percussiveness is >= the previous best average (calculated without
						// divisions)
						if (totalPercussiveness * bestPixellatedBeamWidth >= bestTotal * pixellatedBeamWidth) {
							bestTotal = totalPercussiveness;
							bestBeamWidth = beamWidthNow;
							bestPixellatedBeamWidth = pixellatedBeamWidth;
						}
					}
				}
			}
		}

		int32_t beamBackEdge = samplePos
		                       + (int32_t)(((int64_t)bestBeamWidth * (timeStretchRatio - kMaxSampleValue)) >> 25)
		                             * playDirection; // The real, non-pixelated one

		// The actual first sample of the waveform in our given direction, regardless of our elected start-point
		int32_t waveformStartSample = (playDirection == 1) ? 0 : sample->lengthInSamples - 1;

		// The actual last sample of the waveform in our given direction, regardless of our elected start-point
		int32_t waveformEndSample = (playDirection == 1) ? sample->lengthInSamples : -1;

		// Still must make sure we didn't go back beyond the start of the waveform, which can end up happening from the
		// heavily pixellated search thing above
		if ((int32_t)(beamBackEdge - waveformStartSample) * playDirection < 0) {
			beamBackEdge = waveformStartSample;
		}

		if (!olderPartReader.clusters[0]) {
			D_PRINTLN("No cluster!!!");
		}

		// That's the beamWidthOnRepitchedWaveform
		samplesTilHopEnd = ((uint64_t)bestBeamWidth << 24) / (uint32_t)phaseIncrement;
		if (samplesTilHopEnd < 1) {
			samplesTilHopEnd = 1; // Can happen if pitch up very high and also time-stretch sped up a lot
		}

		crossfadeLengthSamples =
		    multiply_32x32_rshift32_rounded(samplesTilHopEnd, crossfadeProportional) + crossfadeAbsolute * 4;
		if (crossfadeLengthSamples >= (samplesTilHopEnd >> 1)) {
			crossfadeLengthSamples = (samplesTilHopEnd >> 1);
		}

		samplesTilHopEnd -= crossfadeLengthSamples;

		// Apply maxHopLength
		samplesTilHopEnd = std::min(samplesTilHopEnd, maxHopLength);
		if (samplesTilHopEnd < 1) {
			samplesTilHopEnd = 1;
		}
		crossfadeLengthSamples = std::min<int32_t>(samplesTilHopEnd, crossfadeLengthSamples);
		if (crossfadeLengthSamples < 1) {
			crossfadeLengthSamples = 1;
		}

		crossfadeIncrement = (uint32_t)kMaxSampleValue / (uint32_t)crossfadeLengthSamples;
		crossfadeProgress = 0;

		// Make sure we haven't shot past end of waveform. If so, we don't want this new play-head sounding
		if ((int32_t)(beamBackEdge - waveformEndSample) * playDirection >= 0) {
			playHeadStillActive[PLAY_HEAD_NEWER] = false;
			return true; // But don't cut the VoiceSample entirely
		}

		newHeadBytePos = sample->audioDataStartPosBytes + beamBackEdge * bytesPerSample;

		// Before the phase search, so that searches around wherever we really start
		clampToStartIfNotLoaded();
	}

skipPercStuff:

	// AudioEngine::logAction("phase search init");

	// Search for minimum phase disruption on crossfade. Crucially, the exact instant in time we're going to be
	// examining is not the beginning play-point of the new play-head, but the point half-way through the crossfade
	// later. Remember that!
	if (playHeadStillActive[PLAY_HEAD_OLDER]) { // Added condition, Aug 2019. Surely this makes sense...
		int32_t crossfadeLengthSamplesSource = ((uint64_t)crossfadeLengthSamples * phaseIncrement) >> 24;

		if (hqMode) {
			int32_t hqBestOffset = 0;
			if (alignPhaseHq(sample, oldHeadBytePos, newHeadBytePos, crossfadeLengthSamplesSource, samplesTilHopEnd,
			                 phaseIncrement, playDirection, numChannels, olderPartReader.oscPos, hqBestOffset,
			                 additionalOscPos, crossfadeCorrelationQ15)) {
				newHeadBytePos += hqBestOffset;
				if ((newHeadBytePos - waveformStartByte) * playDirection < 0) {
					newHeadBytePos = waveformStartByte;
				}
				int32_t beforeClamp = newHeadBytePos;
				clampToStartIfNotLoaded();
				if (newHeadBytePos != beforeClamp) {
					additionalOscPos = 0;
					crossfadeCorrelationQ15 = 16384;
				}
			}
			goto skipSearch;
		}

		int32_t lengthToAverageEach = ((uint64_t)phaseIncrement * TimeStretch::Crossfade::kMovingAverageLength) >> 24;
		lengthToAverageEach = std::clamp(lengthToAverageEach, 1_i32,
		                                 TimeStretch::Crossfade::kMovingAverageLength * 2); // Keep things sensible

		bool success;

		int32_t oldHeadTotals[TimeStretch::Crossfade::kNumMovingAverages];
		if (oldHeadBytePos < (int32_t)sample->audioDataStartPosBytes) {
			goto skipSearch; // Would probably be possible on a pitch-adjusted reversed waveform if we'd got past the
			                 // end and were "buffering zeros"
		}
		success = sample->getAveragesForCrossfade(oldHeadTotals, oldHeadBytePos, crossfadeLengthSamplesSource,
		                                          playDirection, lengthToAverageEach);
		if (!success) {
			goto skipSearch;
		}

		int32_t newHeadTotals[TimeStretch::Crossfade::kNumMovingAverages];
		if (ALPHA_OR_BETA_VERSION && newHeadBytePos < (int32_t)sample->audioDataStartPosBytes) {
			FREEZE_WITH_ERROR("E285");
		}
		success = sample->getAveragesForCrossfade(newHeadTotals, newHeadBytePos, crossfadeLengthSamplesSource,
		                                          playDirection, lengthToAverageEach);
		if (!success) {
			goto skipSearch;
		}

		int32_t bestDifferenceAbs = getTotalDifferenceAbs(oldHeadTotals, newHeadTotals);
		int32_t bestOffset = 0;

		int32_t initialTotalChange = getTotalChange(oldHeadTotals, newHeadTotals);

		int32_t searchDirection = playDirection;

		int32_t readByte[TimeStretch::Crossfade::kNumMovingAverages + 1];

		int32_t samplePos = (uint32_t)(newHeadBytePos - sample->audioDataStartPosBytes) / (uint8_t)bytesPerSample;

		int32_t samplePosMidCrossfade = samplePos + (crossfadeLengthSamplesSource >> 1) * playDirection;

		int32_t readSample =
		    samplePosMidCrossfade
		    - ((lengthToAverageEach * TimeStretch::Crossfade::kNumMovingAverages) >> 1) * playDirection;

		int32_t firstReadByte = readSample * bytesPerSample + sample->audioDataStartPosBytes;

		int32_t maxSearchSize = (samplesTilHopEnd * 40) >> 8; // I don't remember the logic behind this line...
		maxSearchSize = ((uint64_t)maxSearchSize * phaseIncrement) >> 24;

#if MEASURE_HOP_END_PERFORMANCE
		maxSearchSize = 441;
#endif

		// Allow tracking down to around 45Hz, at input. We >>1 again because this limit is just
		// for searching in one direction, and we're going to do both directions.
		int32_t limit = (sample->sampleRate / 45) >> 1;
		maxSearchSize = std::min(maxSearchSize, limit);
		D_PRINTLN("max search length:  %d", maxSearchSize);

		int32_t numFullDirectionsSearched = 0;
		int32_t timesSignFlipped = 0;

		// Do the search. We'll come back again to search in the other direction too. Or we may come back sooner if we
		// quickly decide that the other search direction would be better

		if (false) {
restartSearchWithOtherDirection:
			searchDirection = -searchDirection;
		}

startSearch:
		// AudioEngine::logAction("startSearch:");

		int32_t bytesPerSampleTimesSearchDirection = bytesPerSample * searchDirection;

		int32_t lastTotalChange = initialTotalChange;
		readByte[0] = firstReadByte;

		int32_t searchDirectionRelativeToPlayDirection = searchDirection * playDirection;
		if (searchDirectionRelativeToPlayDirection == -1) {
			readByte[0] -= playDirection * bytesPerSample;
		}

		int32_t newHeadRunningTotals[TimeStretch::Crossfade::kNumMovingAverages];
		for (int32_t i = 0; i < TimeStretch::Crossfade::kNumMovingAverages; i++) {
			newHeadRunningTotals[i] = newHeadTotals[i];
			readByte[i + 1] = readByte[i] + lengthToAverageEach * bytesPerSample * playDirection;
		}

		int32_t offsetNow = 0;
		int32_t numSamplesLeftThisSearch = maxSearchSize;

		do { // This will get restarted multiple times as we cross cluster boundaries and stuff

			// Ok, we're gonna read some samples...
			int32_t numSamplesThisRead = numSamplesLeftThisSearch;

			char const* __restrict__ currentPos[TimeStretch::Crossfade::kNumMovingAverages + 1];

			// Setup the various points between the moving averages
			for (int32_t i = 0; i < TimeStretch::Crossfade::kNumMovingAverages + 1; i++) {

				int32_t bytesTilWaveformEnd =
				    (searchDirection == 1)
				        ? (sample->audioDataStartPosBytes + sample->audioDataLengthBytes - readByte[i])
				        : readByte[i] - ((int32_t)sample->audioDataStartPosBytes - bytesPerSample);

				if (bytesTilWaveformEnd <= 0) {
					goto searchNextDirection;
				}

				int32_t whichCluster = readByte[i] >> audioFileManager.clusterSizeMagnitude;
				Cluster* cluster = sample->clusters.getElement(whichCluster)->cluster;
				if (!cluster || !cluster->loaded) {
					goto skipSearch;
				}

				int32_t bytePosWithinCluster = readByte[i] & (audioFileManager.clusterSize - 1);

				int32_t bytesLeftThisCluster =
				    (searchDirection == -1)
				        ? (bytePosWithinCluster + bytesPerSample)
				        : (audioFileManager.clusterSize - bytePosWithinCluster + bytesPerSample - 1);

				int32_t bytesWeMayRead = std::min(bytesTilWaveformEnd, bytesLeftThisCluster);

				int32_t bytesWeWantToRead = numSamplesThisRead * bytesPerSample;
				if (bytesWeWantToRead > bytesWeMayRead) {
					numSamplesThisRead = (uint32_t)bytesWeMayRead / (uint8_t)bytesPerSample;
				}

				currentPos[i] = &cluster->data[bytePosWithinCluster] - 4 + byteDepth;
			}

			// Alright, read those samples for our currently worked out little bit until we reach a cluster boundary or
			// something
			static_assert(TimeStretch::Crossfade::kNumMovingAverages == 3);
			int32_t endOffset = offsetNow + numSamplesThisRead * bytesPerSampleTimesSearchDirection;
			const int32_t old0 = oldHeadTotals[0];
			const int32_t old1 = oldHeadTotals[1];
			const int32_t old2 = oldHeadTotals[2];
			const int32_t oldSum = old0 + old1 + old2;
			int32_t run0 = newHeadRunningTotals[0];
			int32_t run1 = newHeadRunningTotals[1];
			int32_t run2 = newHeadRunningTotals[2];
			char const* __restrict__ pos0 = currentPos[0];
			char const* __restrict__ pos1 = currentPos[1];
			char const* __restrict__ pos2 = currentPos[2];
			char const* __restrict__ pos3 = currentPos[3];

			auto runPhaseSearch = [&](auto readSampleFn, auto applyDirFn) -> int32_t {
				do {
					int32_t v0 = readSampleFn(pos0);
					int32_t v1 = readSampleFn(pos1);
					int32_t v2 = readSampleFn(pos2);
					int32_t v3 = readSampleFn(pos3);
					pos0 += bytesPerSampleTimesSearchDirection;
					pos1 += bytesPerSampleTimesSearchDirection;
					pos2 += bytesPerSampleTimesSearchDirection;
					pos3 += bytesPerSampleTimesSearchDirection;

					run0 += applyDirFn(v1 - v0);
					run1 += applyDirFn(v2 - v1);
					run2 += applyDirFn(v3 - v2);

					int32_t d0 = run0 - old0;
					if (d0 < 0)
						d0 = -d0;
					int32_t d1 = run1 - old1;
					if (d1 < 0)
						d1 = -d1;
					int32_t d2 = run2 - old2;
					if (d2 < 0)
						d2 = -d2;
					int32_t differenceAbs = d0 + d1 + d2;

					// If our very first read is worse, let's switch search direction right now - that'll improve our odds
					if (offsetNow == 0 && searchDirectionRelativeToPlayDirection == 1 && !numFullDirectionsSearched
					    && differenceAbs > bestDifferenceAbs) {
						return 1; // restartSearchWithOtherDirection
					}

					offsetNow += bytesPerSampleTimesSearchDirection;

					// Keep track of best match
					bool thisOffsetIsBestMatch = (differenceAbs < bestDifferenceAbs);
					if (thisOffsetIsBestMatch) {
						bestDifferenceAbs = differenceAbs;
						bestOffset = offsetNow;
					}

					int32_t thisTotalChange = (run0 + run1 + run2) - oldSum;

					// If sign just flipped...
					if (((uint32_t)thisTotalChange >> 31) != ((uint32_t)lastTotalChange >> 31)) {
						// If best was this one or last one
						if (phaseIncrement != kMaxSampleValue
						    && (thisOffsetIsBestMatch
						        || bestOffset == offsetNow - bytesPerSampleTimesSearchDirection)) {
							uint32_t thisTotalDifferenceAbs = std::abs(thisTotalChange);
							uint32_t lastTotalDifferenceAbs = std::abs(lastTotalChange);
							additionalOscPos = ((uint64_t)lastTotalDifferenceAbs << 24)
							                   / (uint32_t)(lastTotalDifferenceAbs + thisTotalDifferenceAbs);
							if (searchDirectionRelativeToPlayDirection == -1) {
								additionalOscPos = kMaxSampleValue - additionalOscPos;
							}
							if (thisOffsetIsBestMatch != (searchDirectionRelativeToPlayDirection == -1)) {
								bestOffset -= bytesPerSample * playDirection;
							}
						}

						timesSignFlipped++;
#if !MEASURE_HOP_END_PERFORMANCE
						if (timesSignFlipped >= 4) {
							return 2; // stopSearch
						}
#endif
					}

					lastTotalChange = thisTotalChange;
				} while (offsetNow != endOffset);
				return 0;
			};

			auto readMono = [](char const* p) -> int32_t { return *(int32_t const*)p >> 16; };
			auto readStereo = [byteDepth](char const* p) -> int32_t {
				return (*(int32_t const*)p >> 16) + (*(int32_t const*)(p + byteDepth) >> 16);
			};
			auto dirPos = [](int32_t d) -> int32_t { return d; };
			auto dirNeg = [](int32_t d) -> int32_t { return -d; };

			int32_t searchExit;
			if (numChannels == 2) {
				searchExit = (searchDirectionRelativeToPlayDirection == 1) ? runPhaseSearch(readStereo, dirPos)
				                                                           : runPhaseSearch(readStereo, dirNeg);
			}
			else {
				searchExit = (searchDirectionRelativeToPlayDirection == 1) ? runPhaseSearch(readMono, dirPos)
				                                                           : runPhaseSearch(readMono, dirNeg);
			}

			newHeadRunningTotals[0] = run0;
			newHeadRunningTotals[1] = run1;
			newHeadRunningTotals[2] = run2;

			if (searchExit == 1) {
				goto restartSearchWithOtherDirection;
			}
			if (searchExit == 2) {
				goto stopSearch;
			}

			numSamplesLeftThisSearch -= numSamplesThisRead;

			for (int32_t i = 0; i < TimeStretch::Crossfade::kNumMovingAverages + 1; i++) {
				readByte[i] += bytesPerSampleTimesSearchDirection * numSamplesThisRead;
			}

		} while (numSamplesLeftThisSearch);

searchNextDirection:
		// Search the other direction if we haven't already
		numFullDirectionsSearched++;
		if (numFullDirectionsSearched < 2) {
			goto restartSearchWithOtherDirection;
		}

stopSearch:

		if (phaseIncrement != kMaxSampleValue) {
			additionalOscPos += olderPartReader.oscPos;
			if (additionalOscPos >= kMaxSampleValue) {
				additionalOscPos -= kMaxSampleValue;
				bestOffset += bytesPerSample * playDirection;
			}
		}

		newHeadBytePos += bestOffset;

		// The above is supposed to not go back beyond the start of the waveform, but there must be some bug because it
		// does. Until I fix that, this check ensures we stay within the waveform
		if ((newHeadBytePos - waveformStartByte) * playDirection < 0) {
			D_PRINTLN("avoided going before 0: %s", newHeadBytePos - waveformStartByte);
			newHeadBytePos = waveformStartByte;
		}

		// The search may have moved us back over the start marker a little
		clampToStartIfNotLoaded();
	}

skipSearch:

#if TIME_STRETCH_ENABLE_BUFFER
	// If we might want to set up reading from buffer...
	if (bufferFillingMode != BUFFER_FILLING_OFF // If not OFF, it can only be OLDER or NEITHER - it gets changed above
	    && phaseIncrement != kMaxSampleValue) {

		if (!olderPartReader.clusters[0]) {
			D_PRINTLN("aaa");
		}

		int32_t bytesBehind = (olderPartReader.getPlayByteLowLevel(sample, guide) - newHeadBytePos) * playDirection;

		D_PRINTLN("bytesBehind:  %d", bytesBehind);

		// Only proceed if newer head is earlier than older one
		if (bytesBehind < 0)
			goto optForDirectReading;

		uint32_t samplesBehind = (uint32_t)bytesBehind / (uint8_t)(sample->numChannels * sample->byteDepth);
		int32_t samplesBehindOnRepitchedWaveform = ((uint64_t)samplesBehind << 24) / (uint32_t)phaseIncrement;
		int32_t maxSamplesBehind = TimeStretch::BUFFER_SIZE - (SSI_TX_BUFFER_NUM_SAMPLES - 1);

		// Check we're not earlier by too much - which would usually be because we just looped
		if (samplesBehindOnRepitchedWaveform > maxSamplesBehind)
			goto optForDirectReading;

		if (bufferSamplesWritten < samplesBehindOnRepitchedWaveform) {

			D_PRINTLN("nope");

			D_PRINTLN("samplesBehindOnRepitchedWaveform:  %d bufferSamplesWritten:  %d",
			          samplesBehindOnRepitchedWaveform, bufferSamplesWritten);
			goto optForDirectReading;
		}

		D_PRINTLN("samplesBehindOnRepitchedWaveform:  %d", samplesBehindOnRepitchedWaveform);

		if (!samplesBehindOnRepitchedWaveform) {
			// D_PRINTLN("new head reading non-buffered and writing to buffer");
			voiceSample->cloneFrom(&olderPartReader, false);
			newerHeadReadingFromBuffer = false;
			olderHeadReadingFromBuffer = true;
			olderBufferReadPos = bufferWritePos; // TODO: is this right?
			if (olderBufferReadPos != bufferWritePos)
				D_PRINTLN("aaaaaaaaaaaa!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!");
			bufferFillingMode = BUFFER_FILLING_NEWER;
		}
		else {
			// D_PRINTLN("new head reading buffered");
			newerBufferReadPos =
			    (uint32_t)(bufferWritePos - samplesBehindOnRepitchedWaveform) & (TimeStretch::BUFFER_SIZE - 1);
			newerHeadReadingFromBuffer = true;
			D_PRINTLN("samples behind:  %d", samplesBehindOnRepitchedWaveform);
		}
	}

	// Or, set up reading directly from audio file Clusters
	else {
optForDirectReading:
		// D_PRINTLN("head reading non-buffered");
		newerHeadReadingFromBuffer = false;
#endif

		bool success =
		    setupNewPlayHead(sample, voiceSample, guide, newHeadBytePos, additionalOscPos, priorityRating, loopingType);
		if (!success) {

			D_PRINTLN("setupNewPlayHead failed. Sticking with old");

			// If that was because the Cluster to start in isn't loaded yet, it's now in the loading queue. Hold a
			// reason on it, so letting go of the new play-head's reasons below doesn't take it back out of the queue,
			// and it can be loaded by the time we try again
			Cluster* wanted = voiceSample->clusters[0];
			keepClusterForHopRetry((wanted && !wanted->loaded) ? wanted : nullptr);

			voiceSample->cloneFrom(&olderPartReader, true); // Steals all reasons back
			playHeadStillActive[PLAY_HEAD_NEWER] = playHeadStillActive[PLAY_HEAD_OLDER];
			playHeadStillActive[PLAY_HEAD_OLDER] = false;

			crossfadeIncrement = 0;
			samplesTilHopEnd = 500; // Come back in a while and try again
		}
		else {
			keepClusterForHopRetry(nullptr); // The new play-head holds its own reasons now
		}

#if TIME_STRETCH_ENABLE_BUFFER
		// We've stopped writing to the buffer for now, but it might still be being read from
		if (bufferFillingMode == BUFFER_FILLING_OLDER)
			bufferFillingMode = BUFFER_FILLING_NEITHER;
	}

	int32_t newBufferFillingMode =
	    BUFFER_FILLING_NEWER; // Letting it fill from the older buffer initially caused problems
	reassessWhetherToBeFillingBuffer(phaseIncrement, timeStretchRatio, newBufferFillingMode, numChannels);

#else
	// If no one's reading from the buffer anymore, stop filling it
	if (buffer && !olderHeadReadingFromBuffer) { // olderHeadReadingFromBuffer will always be false - we set it above,
		                                         // at the start
		delugeDealloc(buffer);
		buffer = NULL;
		D_PRINTLN("abandoning buffer!!!!!!!!!!!!!!!!");
	}

#endif

	updateClustersForHopBack(sample, samplePos, timeStretchRatio, phaseIncrement, playDirection, priorityRating);

#if MEASURE_HOP_END_PERFORMANCE
	uint16_t endTime = MTU2.TCNT_0;
	uint16_t timeTaken = endTime - startTime;
	D_PRINTLN("hop end time:  %d", timeTaken);
#endif

	AudioEngine::logAction("/hopEnd");

	return true;
}

/**
 * Unassign the remainder of the sample clusters and set the time back to the beginning
 * Note - not perfectly thread safe for samples which are less than 64k in size. An allocation
 * between unassigning reasons and setupClustersForPlayFromByte can lead to an
 * incorrect steal and then re allocation as the sample may briefly have 0 reasons
 */
bool TimeStretcher::setupNewPlayHead(Sample* sample, VoiceSample* voiceSample, SamplePlaybackGuide* guide,
                                     int32_t newHeadBytePos, int32_t additionalOscPos, int32_t priorityRating,
                                     LoopType loopingType) {
	// clear the current reasons since setting up the clusters will add new ones
	voiceSample->unassignAllReasons(false);
	bool success = voiceSample->setupClustersForPlayFromByte(guide, sample, newHeadBytePos, priorityRating);
	if (!success) {
		return false;
	}

	success = voiceSample->changeClusterIfNecessary(
	    guide, sample, (loopingType == LoopType::LOW_LEVEL),
	    priorityRating); // Set looping as false - change in June 2019. Pretty sure this is right...
	if (!success) {
		return false;
	}

	voiceSample->interpolationBufferSizeLastTime = 0;
	voiceSample->oscPos = additionalOscPos;
	if (!voiceSample->clusters[0]) {
		playHeadStillActive[PLAY_HEAD_NEWER] = false;
		D_PRINTLN("new no longer active");
	}

	return true;
}

#if TIME_STRETCH_ENABLE_BUFFER
void TimeStretcher::reassessWhetherToBeFillingBuffer(int32_t phaseIncrement, int32_t timeStretchRatio,
                                                     int32_t newBufferFillingMode, int32_t numChannels) {

	// If not currently filling buffer...
	if (bufferFillingMode == BUFFER_FILLING_OFF) {

		// If need to start filling buffer...
		if (phaseIncrement != kMaxSampleValue && timeStretchRatio < kMaxSampleValue) {

			bool success = allocateBuffer(numChannels);
			if (success) {
				bufferFillingMode = newBufferFillingMode;

				bufferWritePos = 0;
				bufferSamplesWritten = 0;
				D_PRINTLN("setting up buffer !!!!!!!!!!!!!!!!");
				if (bufferFillingMode == BUFFER_FILLING_OLDER)
					D_PRINTLN(" - filling older");
				else
					D_PRINTLN(" - filling newer");
			}
		}
	}

	// Or if we have been filling buffer...
	else {

		// If no one's reading from the buffer anymore, stop filling it
		if (!newerHeadReadingFromBuffer && !olderHeadReadingFromBuffer && bufferFillingMode == BUFFER_FILLING_NEITHER) {
			bufferFillingMode = BUFFER_FILLING_OFF;
			delugeDealloc(buffer);
			buffer = NULL;
			D_PRINTLN("abandoning buffer!!!!!!!!!!!!!!!!");
		}
	}
}
#endif

bool TimeStretcher::allocateBuffer(int32_t numChannels) {
	buffer = (int32_t*)allocMaxSpeed(TimeStretch::kBufferSize * sizeof(int32_t) * numChannels);
	return (buffer != NULL);
}

void TimeStretcher::readFromBuffer(int32_t* __restrict__ oscBufferPos, int32_t numSamples, int32_t numChannels,
                                   int32_t numChannelsAfterCondensing, int32_t sourceAmplitudeNow,
                                   int32_t amplitudeIncrementNow, int32_t* __restrict__ bufferReadPos) {

	int32_t* oscBufferEndNow = oscBufferPos + numSamples * numChannelsAfterCondensing;
	int32_t readPos = *bufferReadPos;
	int32_t const* __restrict__ buf = buffer;
	constexpr int32_t kMask = TimeStretch::kBufferSize - 1;

	if (numChannels == 2 && numChannelsAfterCondensing == 2) {
#if defined(__ARM_NEON)
		int32x2_t vAmp = vdup_n_s32(sourceAmplitudeNow);
		const int32x2_t vAmpInc = vdup_n_s32(amplitudeIncrementNow);
		do {
			int32x2_t vSample = vld1_s32(&buf[readPos * 2]);
			readPos = (readPos + 1) & kMask;
			vAmp = vadd_s32(vAmp, vAmpInc);
			int32x2_t vOut = vld1_s32(oscBufferPos);
			vst1_s32(oscBufferPos, vadd_s32(vOut, vshr_n_s32(vqdmulh_s32(vSample, vAmp), 1)));
			oscBufferPos += 2;
		} while (oscBufferPos != oscBufferEndNow);
#else
		do {
			int32_t s0 = buf[readPos * 2];
			int32_t s1 = buf[readPos * 2 + 1];
			readPos = (readPos + 1) & kMask;
			sourceAmplitudeNow += amplitudeIncrementNow;
			oscBufferPos[0] += multiply_32x32_rshift32(s0, sourceAmplitudeNow);
			oscBufferPos[1] += multiply_32x32_rshift32(s1, sourceAmplitudeNow);
			oscBufferPos += 2;
		} while (oscBufferPos != oscBufferEndNow);
#endif
	}
	else if (numChannels == 2) {
		do {
			int32_t s = (buf[readPos * 2] >> 1) + (buf[readPos * 2 + 1] >> 1);
			readPos = (readPos + 1) & kMask;
			sourceAmplitudeNow += amplitudeIncrementNow;
			*oscBufferPos++ += multiply_32x32_rshift32(s, sourceAmplitudeNow);
		} while (oscBufferPos != oscBufferEndNow);
	}
	else {
		do {
			int32_t s = buf[readPos];
			readPos = (readPos + 1) & kMask;
			sourceAmplitudeNow += amplitudeIncrementNow;
			*oscBufferPos++ += multiply_32x32_rshift32(s, sourceAmplitudeNow);
		} while (oscBufferPos != oscBufferEndNow);
	}

	*bufferReadPos = readPos;
}

// Adds reason if this one wasn't already remembered here.
// And just to be super clear, this is for remembering links to *PERC CACHE Clusters*! Not just regular audio data
// Clusters.
void TimeStretcher::rememberPercCacheCluster(Cluster* cluster) {

	if (percCacheClustersNearby[0] == cluster || percCacheClustersNearby[1] == cluster) {
		return;
	}

	audioFileManager.addReasonToCluster(cluster);

	if (percCacheClustersNearby[0]) {
		audioFileManager.removeReasonFromCluster(percCacheClustersNearby[0],
		                                         "E133"); // Steven G got this on V3.1.5, Feb 2021!
	}
	percCacheClustersNearby[0] = percCacheClustersNearby[1];

	percCacheClustersNearby[1] = cluster;
}

// This is just responsible for adding reasons to the upcoming Clusters of sample audio data that the perc lookahead is
// going to need in the next little while, to reserve it and hopefully make sure it's loaded and in memory when we need
// it.
void TimeStretcher::updateClustersForPercLookahead(Sample* sample, uint32_t sourceBytePos, int32_t playDirection) {
	int32_t clusterIndex = sourceBytePos >> audioFileManager.clusterSizeMagnitude;

	if (!clustersForPercLookahead[0] || clustersForPercLookahead[0]->clusterIndex != clusterIndex) {
		unassignAllReasonsForPercLookahead();

		int32_t nextClusterIndex = clusterIndex;
		for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
			if (nextClusterIndex < sample->getFirstClusterIndexWithAudioData()
			    || nextClusterIndex >= sample->getFirstClusterIndexWithNoAudioData()) {
				break; // If no more Clusters
			}
			clustersForPercLookahead[l] =
			    sample->clusters.getElement(nextClusterIndex)->getCluster(sample, nextClusterIndex, CLUSTER_ENQUEUE);
			if (!clustersForPercLookahead[l]) {
				break;
			}
			nextClusterIndex += playDirection;
		}
	}
}

// Works out the earliest the next hop could start the new play-head, and holds reasons for the Clusters from there on,
// up to the one samplePos is in, so they're enqueued now and have time to load before the hop.
void TimeStretcher::updateClustersForHopBack(Sample* sample, int64_t samplePos, int32_t timeStretchRatio,
                                             int32_t phaseIncrement, int32_t playDirection, int32_t priorityRating) {
	HopParams params = getHopParams(timeStretchRatio, hqMode);

	// The widest beam hopEnd() can pick. Its random element can make minBeamWidth nearly twice as big
	int32_t widestBeam = std::max(params.maxBeamWidth, params.minBeamWidth << 1);
	widestBeam = ((uint64_t)(uint32_t)widestBeam * (uint32_t)phaseIncrement) >> 24;

	// When time is slowed down, the beam's back edge is behind samplePos by half the beam times how much slower. Then
	// the phase search can move it back by up to half its search limit, and one more sample for sub-sample alignment
	int64_t samplesBack = ((sample->sampleRate / (hqMode ? 43 : 45)) >> 1) + 1;
	if (timeStretchRatio < kMaxSampleValue) {
		samplesBack += ((int64_t)widestBeam * (kMaxSampleValue - timeStretchRatio)) >> 25;
	}

	int64_t lastSample = sample->lengthInSamples - 1;
	int64_t earliestSample = std::clamp<int64_t>(samplePos - samplesBack * playDirection, 0, lastSample);
	int64_t latestSample = std::clamp<int64_t>(samplePos, 0, lastSample);

	int32_t bytesPerSample = sample->numChannels * sample->byteDepth;
	int32_t firstClusterIndex =
	    (sample->audioDataStartPosBytes + earliestSample * bytesPerSample) >> audioFileManager.clusterSizeMagnitude;
	int32_t lastClusterIndex =
	    (sample->audioDataStartPosBytes + latestSample * bytesPerSample) >> audioFileManager.clusterSizeMagnitude;

	if (clustersForHopBack[0] && clustersForHopBack[0]->clusterIndex == firstClusterIndex) {
		return;
	}

	Cluster* newClusters[kNumClustersLoadedAhead] = {};
	int32_t clusterIndex = firstClusterIndex;
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		if (clusterIndex < sample->getFirstClusterIndexWithAudioData()
		    || clusterIndex >= sample->getFirstClusterIndexWithNoAudioData()) {
			break;
		}
		newClusters[l] = sample->clusters.getElement(clusterIndex)
		                     ->getCluster(sample, clusterIndex, CLUSTER_ENQUEUE, priorityRating);
		if (!newClusters[l] || clusterIndex == lastClusterIndex) {
			break;
		}
		clusterIndex += playDirection;
	}

	// Only let go of the old ones now, so any we still want which are waiting to load don't drop out of the queue
	unassignAllReasonsForHopBack();
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		clustersForHopBack[l] = newClusters[l];
	}
}

void TimeStretcher::setupCrossfadeFromCache(SampleCache* cache, int32_t cacheBytePos, int32_t numChannels) {

	int32_t numSamplesThisCacheRead = std::min(samplesTilHopEnd, (int32_t)TimeStretch::kBufferSize - 1);

	// Ignore loop end point

	int32_t originalCacheWriteBytePos = cache->writeBytePos;

	// If we've reached the end of what's been written to the cache...
	int32_t bytesTilCacheEnd = cache->writeBytePos - cacheBytePos;
	if (bytesTilCacheEnd <= kCacheByteDepth * numChannels) {
		return;
	}

	int32_t cachedClusterIndex = cacheBytePos >> audioFileManager.clusterSizeMagnitude;
	int32_t bytePosWithinCluster = cacheBytePos & (audioFileManager.clusterSize - 1);

	Cluster* cacheCluster = cache->getCluster(cachedClusterIndex);
	if (ALPHA_OR_BETA_VERSION && !cacheCluster) { // If it got stolen - but we should have already detected this above
		FREEZE_WITH_ERROR("E178");
	}
	int32_t* __restrict__ readPos = (int32_t*)&cacheCluster->data[bytePosWithinCluster - 4 + kCacheByteDepth];

	int32_t bytesTilCacheClusterEnd =
	    audioFileManager.clusterSize - bytePosWithinCluster
	    + (kCacheByteDepth * numChannels - 1); // Add one-byte-less-than-a-sample to it, so it'll round up
	if (bytesTilCacheClusterEnd <= kCacheByteDepth * numChannels) {
		return; // TODO: allow it go to the next Cluster
	}

	if (!buffer) {
		bool success = allocateBuffer(numChannels);
		if (!success) {
			return;
		}
	}

	// If we're really unlucky, allocating the buffer may have stolen from the cache
	if (originalCacheWriteBytePos != cache->writeBytePos) {
		delugeDealloc(buffer);
		buffer = NULL;
		return;
	}

	int32_t bytesTilThisWindowEnd = std::min(bytesTilCacheClusterEnd, bytesTilCacheEnd);

	int32_t samplesTilThisWindowEnd = 0;
	if constexpr (kCacheByteDepth == 3) {
		// Will round up, cos we did that additional bit above
		samplesTilThisWindowEnd = (uint32_t)bytesTilThisWindowEnd / (uint8_t)(numChannels * kCacheByteDepth);
	}
	else {
		samplesTilThisWindowEnd = bytesTilThisWindowEnd >> kCacheByteDepthMagnitude;
		if (numChannels == 2) {
			samplesTilThisWindowEnd >>= 1;
		}
	}

	if (samplesTilThisWindowEnd < numSamplesThisCacheRead) {
		numSamplesThisCacheRead = samplesTilThisWindowEnd; // Only do this after we're sure we're not cancelling caching
	}

	if (ALPHA_OR_BETA_VERSION && numSamplesThisCacheRead <= 0) {
		FREEZE_WITH_ERROR("E179");
	}

	for (int32_t i = 0; i < numSamplesThisCacheRead; i++) {

		buffer[i * numChannels] = *readPos;

		readPos = (int32_t*)((char*)readPos + kCacheByteDepth);

		if (numChannels == 2) {
			buffer[i * 2 + 1] = *readPos;

			readPos = (int32_t*)((char*)readPos + kCacheByteDepth);
		}
	}

	olderHeadReadingFromBuffer = true;
	olderBufferReadPos = 0;
	crossfadeIncrement = kMaxSampleValue / (uint16_t)numSamplesThisCacheRead + 1;
	crossfadeProgress = 0;
	crossfadeCorrelationQ15 = 32767;

	D_PRINTLN("doing crossfade from cache, length:  %d", numSamplesThisCacheRead);

#if TIME_STRETCH_ENABLE_BUFFER
	bufferWritePos = TimeStretch::BUFFER_SIZE - 1; // To trick it out of trying to do a "normal" thing later
	bufferFillingMode = BUFFER_FILLING_OFF;
#endif
}

int32_t TimeStretcher::getSamplePos(int32_t playDirection) {
	if (playDirection == 1) {
		return samplePosBig >> 24;
	}
	else {
		return (samplePosBig + 16777215) >> 24;
	}
}

/*
int32_t a = getSine(((olderPlayPos & 63) << 20), 26) >> 11;
outputBuffer[1] = a * sample->percCacheMemory[(timeStretcher->distanceSinceStart >> PERC_BUFFER_REDUCTION_MAGNITUDE) >>
24];
//if (samplesTilHopEnd <= 3) outputBuffer[1] = 536870911;
if (hopStrength >= ((kMaxSampleValue + (kMaxSampleValue >> lShiftAmount)) >> 1) && !lastThingSilentNow) {
    lastThingSilentNow = true;
    outputBuffer[1] = -536870911;
}
*/
