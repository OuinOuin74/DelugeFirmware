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

#include "dsp/timestretch/spectral_stretcher.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "model/sample/sample_playback_guide.h"
#include "playback/playback_handler.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "util/functions.h"
#include <algorithm>
#include <cmath>
#include <new>

namespace {

constexpr float kInvInt32Scale = 1.0f / 2147483648.0f;
constexpr float kTonalityLimitNorm = 8000.0f / static_cast<float>(kSampleRate);
constexpr uint32_t kMinFreeSdramForNewSlot = 1536u * 1024u; // 1.5 MB headroom guard before std::vector allocations

SpectralStretcher* gSlots[SpectralStretcher::kMaxSlots] = {};
float* gSharedSeekBuf[2] = {nullptr, nullptr};

bool hasSdramHeadroom(uint32_t bytesNeeded) {
	void* probe = GeneralMemoryAllocator::get().allocExternal(bytesNeeded);
	if (!probe) {
		return false;
	}
	GeneralMemoryAllocator::get().deallocExternal(probe);
	return true;
}

bool ensureSharedSeekBuffer() {
	if (gSharedSeekBuf[0] && gSharedSeekBuf[1]) {
		return true;
	}
	constexpr size_t kSeekLen = SpectralStretcher::kBlockSamples + SpectralStretcher::kIntervalSamples;
	void* mem = GeneralMemoryAllocator::get().allocExternal(kSeekLen * 2 * sizeof(float));
	if (!mem) {
		return false;
	}
	gSharedSeekBuf[0] = static_cast<float*>(mem);
	gSharedSeekBuf[1] = gSharedSeekBuf[0] + kSeekLen;
	return true;
}

struct LoopBounds {
	int64_t startSample;
	int64_t endSample;
	int64_t lengthSamples;
	bool active;
};

LoopBounds getLoopBounds(Sample* sample, SamplePlaybackGuide* guide, int32_t playDirection, LoopType loopingType) {
	if (loopingType == LoopType::NONE) {
		return {0, 0, 0, false};
	}
	int32_t bytesPerSample = sample->byteDepth * sample->numChannels;
	int32_t startByteRel = static_cast<int32_t>(guide->getBytePosToStartPlayback(true) - sample->audioDataStartPosBytes);
	int32_t endByteRel = static_cast<int32_t>(guide->getBytePosToEndOrLoopPlayback() - sample->audioDataStartPosBytes);
	int64_t startSample = divide_round_negative(startByteRel, bytesPerSample);
	int64_t endSample = divide_round_negative(endByteRel, bytesPerSample);
	int64_t lengthSamples = (endSample - startSample) * playDirection;
	if (lengthSamples <= 0) {
		return {startSample, endSample, 0, false};
	}
	return {startSample, endSample, lengthSamples, true};
}

inline int64_t mapSampleIndex(int64_t idx, Sample* sample, const LoopBounds& loop, int32_t playDirection) {
	if (loop.active) {
		int64_t rel = (idx - loop.startSample) * playDirection;
		if (rel >= loop.lengthSamples) {
			rel %= loop.lengthSamples;
			idx = loop.startSample + rel * playDirection;
		}
	}
	if (idx < 0 || idx >= sample->lengthInSamples) {
		return -1;
	}
	return idx;
}

inline int32_t floatToInt32Saturated(float v, float scale) {
	float scaled = v * scale;
	if (scaled >= 2147483647.0f) {
		return 2147483647;
	}
	if (scaled <= -2147483648.0f) {
		return -2147483647 - 1;
	}
	return static_cast<int32_t>(scaled);
}

} // namespace

SpectralStretcher* SpectralStretcher::acquire(int32_t numChannels) {
	numChannels = (numChannels >= 2) ? 2 : 1;

	// 1. Prefer an already-configured idle slot matching the exact channel count (0 heap allocations)
	for (auto* slot : gSlots) {
		if (slot && !slot->inUse_ && slot->configuredChannels_ == numChannels) {
			slot->inUse_ = true;
			return slot;
		}
	}

	// 2. Otherwise reuse any idle slot (reconfiguring only if SDRAM headroom is safe)
	for (auto* slot : gSlots) {
		if (slot && !slot->inUse_) {
			if (!slot->ensureConfigured(numChannels)) {
				return nullptr;
			}
			slot->inUse_ = true;
			return slot;
		}
	}

	// 3. Otherwise lazily allocate a new slot in SDRAM if a slot index is free and headroom is safe
	for (auto*& slot : gSlots) {
		if (!slot) {
			if (!hasSdramHeadroom(kMinFreeSdramForNewSlot) || !ensureSharedSeekBuffer()) {
				return nullptr;
			}
			void* mem = GeneralMemoryAllocator::get().allocExternal(sizeof(SpectralStretcher));
			if (!mem) {
				return nullptr;
			}
			auto* created = new (mem) SpectralStretcher();
			if (!created->ensureConfigured(numChannels)) {
				created->~SpectralStretcher();
				GeneralMemoryAllocator::get().deallocExternal(mem);
				return nullptr;
			}
			slot = created;
			slot->inUse_ = true;
			return slot;
		}
	}

	return nullptr;
}

bool SpectralStretcher::ensureConfigured(int32_t numChannels) {
	if (configuredChannels_ == numChannels) {
		return true;
	}
	if (!hasSdramHeadroom(kMinFreeSdramForNewSlot)) {
		return false;
	}
	stretch_.configure(numChannels, kBlockSamples, kIntervalSamples, true);
	configuredChannels_ = numChannels;
	lastPhaseIncrement_ = 0;
	return true;
}

void SpectralStretcher::release() {
	unassignPrefetchClusters();
	inUse_ = false;
}

void SpectralStretcher::unassignPrefetchClusters() {
	for (auto*& cluster : prefetchClusters_) {
		if (cluster) {
			audioFileManager.removeReasonFromCluster(cluster, "E462");
			cluster = nullptr;
		}
	}
}

void SpectralStretcher::updateTranspose(int32_t phaseIncrement) {
	if (phaseIncrement == lastPhaseIncrement_) {
		return;
	}
	lastPhaseIncrement_ = phaseIncrement;
	float pitchFactor = std::clamp(static_cast<float>(phaseIncrement) * (1.0f / 16777216.0f), 0.125f, 8.0f);
	float tonalityLimit = (phaseIncrement != kMaxSampleValue) ? kTonalityLimitNorm : 0.0f;
	stretch_.setTransposeFactor(pitchFactor, tonalityLimit);
}

void SpectralStretcher::updatePrefetchClusters(Sample* sample, int64_t sampleIdx, int32_t playDirection,
                                               int32_t priorityRating) {
	if (sampleIdx < 0 || sampleIdx >= sample->lengthInSamples) {
		return;
	}
	int32_t bytesPerSample = sample->numChannels * sample->byteDepth;
	int32_t bytePos = sample->audioDataStartPosBytes + static_cast<int32_t>(sampleIdx) * bytesPerSample;
	int32_t firstClusterIdx = bytePos >> audioFileManager.clusterSizeMagnitude;

	if (prefetchClusters_[0] && prefetchClusters_[0]->clusterIndex == firstClusterIdx) {
		return;
	}

	Cluster* newClusters[kNumPrefetchClusters] = {};
	int32_t clusterIdx = firstClusterIdx;
	int32_t firstAudioCluster = sample->getFirstClusterIndexWithAudioData();
	int32_t endAudioCluster = sample->getFirstClusterIndexWithNoAudioData();

	for (int32_t l = 0; l < kNumPrefetchClusters; l++) {
		if (clusterIdx < firstAudioCluster || clusterIdx >= endAudioCluster) {
			break;
		}
		newClusters[l] =
		    sample->clusters.getElement(clusterIdx)->getCluster(sample, clusterIdx, CLUSTER_ENQUEUE, priorityRating);
		if (!newClusters[l]) {
			break;
		}
		clusterIdx += playDirection;
	}

	unassignPrefetchClusters();
	for (int32_t l = 0; l < kNumPrefetchClusters; l++) {
		prefetchClusters_[l] = newClusters[l];
	}
}

void SpectralStretcher::readSourceBlock(Sample* sample, SamplePlaybackGuide* guide, int64_t startSampleIdx,
                                        int32_t count, int32_t playDirection, LoopType loopingType,
                                        int32_t priorityRating, float* outL, float* outR) {
	if (count <= 0) {
		return;
	}

	const int32_t byteDepth = sample->byteDepth;
	const int32_t numChannels = sample->numChannels;
	const int32_t bytesPerSample = byteDepth * numChannels;
	const uint32_t bitMask = sample->bitMask;
	const int32_t clusterSize = audioFileManager.clusterSize;
	const int32_t clusterMag = audioFileManager.clusterSizeMagnitude;
	const int32_t clusterMask = clusterSize - 1;
	const LoopBounds loop = getLoopBounds(sample, guide, playDirection, loopingType);

	int64_t firstValidIdx = -1;
	int32_t cachedClusterIdx = -1;
	Cluster* cachedCluster = nullptr;

	for (int32_t i = 0; i < count; i++) {
		int64_t idx = mapSampleIndex(startSampleIdx + static_cast<int64_t>(i) * playDirection, sample, loop,
		                             playDirection);
		if (idx < 0) {
			outL[i] = 0.0f;
			if (outR) {
				outR[i] = 0.0f;
			}
			continue;
		}

		if (firstValidIdx < 0) {
			firstValidIdx = idx;
		}
		int32_t bytePos = sample->audioDataStartPosBytes + static_cast<int32_t>(idx) * bytesPerSample;
		int32_t clusterIdx = bytePos >> clusterMag;

		if (clusterIdx != cachedClusterIdx) {
			cachedClusterIdx = clusterIdx;
			cachedCluster = sample->clusters.getElement(clusterIdx)->cluster;
			if (!cachedCluster || !cachedCluster->loaded) {
				cachedCluster = nullptr;
			}
		}

		if (!cachedCluster) {
			outL[i] = 0.0f;
			if (outR) {
				outR[i] = 0.0f;
			}
			continue;
		}

		int32_t withinCluster = bytePos & clusterMask;
		char const* ptr = &cachedCluster->data[withinCluster] - 4 + byteDepth;
		int32_t rawL = static_cast<int32_t>(static_cast<uint32_t>(*(int32_t const*)ptr) & bitMask);
		outL[i] = static_cast<float>(rawL) * kInvInt32Scale;
		if (outR) {
			int32_t rawR = static_cast<int32_t>(static_cast<uint32_t>(*(int32_t const*)(ptr + byteDepth)) & bitMask);
			outR[i] = static_cast<float>(rawR) * kInvInt32Scale;
		}
	}

	if (firstValidIdx >= 0) {
		updatePrefetchClusters(sample, firstValidIdx, playDirection, priorityRating);
	}
}

void SpectralStretcher::start(Sample* sample, SamplePlaybackGuide* guide, int64_t startSamplePosBig,
                              uint64_t combinedIncrement, int32_t phaseIncrement, int32_t playDirection,
                              LoopType loopingType, int32_t priorityRating) {
	stretch_.reset();
	lastPhaseIncrement_ = 0;
	updateTranspose(phaseIncrement);

	const int32_t inLat = stretch_.inputLatency();
	const int32_t outLat = stretch_.outputLatency();
	const int32_t seekLen = stretch_.seekLength();

	// Position the spectral analysis center at the future handover sample (t = outLat)
	int64_t handoverPosBig = startSamplePosBig + static_cast<int64_t>(outLat) * static_cast<int64_t>(combinedIncrement)
	                                                 * playDirection;
	int64_t handoverSample = handoverPosBig >> 24;
	int64_t seekStartSample = handoverSample - static_cast<int64_t>(seekLen - inLat) * playDirection;

	float* seekOutR = (configuredChannels_ == 2) ? gSharedSeekBuf[1] : nullptr;
	readSourceBlock(sample, guide, seekStartSample, seekLen, playDirection, loopingType, priorityRating,
	                gSharedSeekBuf[0], seekOutR);

	double rate = std::clamp(static_cast<double>(combinedIncrement) / 16777216.0, 0.0625, 8.0);
	stretch_.seek(gSharedSeekBuf, seekLen, rate);

	sourceReadPosBig_ = handoverPosBig + (static_cast<int64_t>(inLat) << 24) * playDirection;
	warmupSamplesRemaining_ = outLat;
	handoverSamplesRemaining_ = kHandoverCrossfadeSamples;
}

int32_t SpectralStretcher::computeInputCount(Sample* sample, SamplePlaybackGuide* guide,
                                             int64_t nominalSamplePosBigAfter, uint64_t combinedIncrement,
                                             int32_t playDirection, LoopType loopingType) {
	const int32_t inLat = stretch_.inputLatency();
	const int32_t outLat = stretch_.outputLatency();

	int64_t targetReadPosBig =
	    nominalSamplePosBigAfter
	    + (static_cast<int64_t>(outLat) * static_cast<int64_t>(combinedIncrement) + (static_cast<int64_t>(inLat) << 24))
	          * playDirection;

	int64_t deltaBig = (targetReadPosBig - sourceReadPosBig_) * playDirection;

	// If synced AudioClip wrapped back to the start of its loop, wrap sourceReadPosBig_ by the same loop length
	if (loopingType != LoopType::NONE) {
		LoopBounds loop = getLoopBounds(sample, guide, playDirection, loopingType);
		if (loop.active) {
			int64_t loopLenBig = loop.lengthSamples << 24;
			if (deltaBig < -(loopLenBig >> 1)) {
				sourceReadPosBig_ -= loopLenBig * playDirection;
				deltaBig += loopLenBig;
			}
			else if (deltaBig > (loopLenBig >> 1)) {
				sourceReadPosBig_ += loopLenBig * playDirection;
				deltaBig -= loopLenBig;
			}
		}
	}

	else if (std::abs(deltaBig >> 24) > kBlockSamples * 2) {
		sourceReadPosBig_ = targetReadPosBig;
		deltaBig = 0;
	}

	int64_t inputSamples64 = (deltaBig + (1LL << 23)) >> 24;
	return static_cast<int32_t>(std::clamp<int64_t>(inputSamples64, 0, kMaxInputPerCall));
}

float SpectralStretcher::getNativeHandoverGainAt(int32_t samplesOffset) const {
	if (warmupSamplesRemaining_ > 0) {
		return 1.0f;
	}
	int32_t rem = handoverSamplesRemaining_ - samplesOffset;
	if (rem <= 0) {
		return 0.0f;
	}
	float progress = static_cast<float>(kHandoverCrossfadeSamples - rem)
	                 * (1.0f / static_cast<float>(kHandoverCrossfadeSamples));
	return 0.5f * (1.0f + std::cos(3.14159265f * progress));
}

void SpectralStretcher::stepWarmup(Sample* sample, SamplePlaybackGuide* guide, int64_t nominalSamplePosBigAfter,
                                   int32_t numSamples, uint64_t combinedIncrement, int32_t phaseIncrement,
                                   int32_t playDirection, LoopType loopingType, int32_t priorityRating) {
	if (warmupSamplesRemaining_ <= 0 || numSamples <= 0) {
		return;
	}
	int32_t stepSamples = std::min(numSamples, warmupSamplesRemaining_);
	updateTranspose(phaseIncrement);

	// Account for the fact that nominalSamplePosBigAfter corresponds to the end of `numSamples`
	int64_t posAtStepEnd =
	    nominalSamplePosBigAfter - static_cast<int64_t>(numSamples - stepSamples) * static_cast<int64_t>(combinedIncrement)
	                                   * playDirection;

	int32_t inputSamples =
	    computeInputCount(sample, guide, posAtStepEnd, combinedIncrement, playDirection, loopingType);

	float* inPtrs[2] = {inputBuf_[0], inputBuf_[1]};
	float* outPtrs[2] = {outputBuf_[0], outputBuf_[1]};

	int64_t readStartIdx = sourceReadPosBig_ >> 24;
	readSourceBlock(sample, guide, readStartIdx, inputSamples, playDirection, loopingType, priorityRating,
	                inputBuf_[0], (configuredChannels_ == 2) ? inputBuf_[1] : nullptr);

	stretch_.process(inPtrs, inputSamples, outPtrs, stepSamples);

	sourceReadPosBig_ += (static_cast<int64_t>(inputSamples) << 24) * playDirection;
	warmupSamplesRemaining_ -= stepSamples;
}

void SpectralStretcher::render(int32_t* __restrict__ destBuffer, Sample* sample, SamplePlaybackGuide* guide,
                               int64_t& nominalSamplePosBig, int32_t numSamples, int32_t sampleSourceNumChannels,
                               int32_t numChannelsInDest, uint64_t combinedIncrement, int32_t phaseIncrement,
                               int32_t playDirection, LoopType loopingType, int32_t priorityRating,
                               bool writingToCache, int32_t amplitude, int32_t amplitudeIncrement) {
	if (numSamples <= 0) {
		return;
	}

	updateTranspose(phaseIncrement);

	// For sequence-synced clips (e.g. AudioClips), keep nominal position locked to the sequencer clock
	// without causing step jitter when VoiceSample splits a single audio callback across a cache boundary.
	if (guide->sequenceSyncLengthTicks && playbackHandler.isEitherClockActive()) {
		int32_t bytesPerSample = sample->numChannels * sample->byteDepth;
		int64_t startSample = static_cast<uint32_t>(guide->startPlaybackAtByte - sample->audioDataStartPosBytes)
		                      / static_cast<uint8_t>(bytesPerSample);
		int64_t syncedNowBig = (startSample + static_cast<int64_t>(guide->getSyncedNumSamplesIn()) * playDirection)
		                       << 24;
		int64_t syncErrBig = (syncedNowBig - nominalSamplePosBig) * playDirection;
		int64_t absErrSamples = std::abs(syncErrBig >> 24);
		if (absErrSamples > SSI_TX_BUFFER_NUM_SAMPLES * 2) {
			// Loop wrap or explicit seek/jump: snap cleanly
			nominalSamplePosBig = syncedNowBig;
		}
		else if (absErrSamples > 2) {
			// Gentle proportional pull toward exact clock position
			nominalSamplePosBig += (syncErrBig >> 3) * playDirection;
		}
	}
	int64_t nominalAfter = nominalSamplePosBig + static_cast<int64_t>(combinedIncrement) * numSamples * playDirection;

	int32_t inputSamples = computeInputCount(sample, guide, nominalAfter, combinedIncrement, playDirection, loopingType);

	float* inPtrs[2] = {inputBuf_[0], inputBuf_[1]};
	float* outPtrs[2] = {outputBuf_[0], outputBuf_[1]};

	int64_t readStartIdx = sourceReadPosBig_ >> 24;
	readSourceBlock(sample, guide, readStartIdx, inputSamples, playDirection, loopingType, priorityRating,
	                inputBuf_[0], (configuredChannels_ == 2) ? inputBuf_[1] : nullptr);

	stretch_.process(inPtrs, inputSamples, outPtrs, numSamples);
	sourceReadPosBig_ += (static_cast<int64_t>(inputSamples) << 24) * playDirection;

	const bool inHandover = (handoverSamplesRemaining_ > 0);
	const bool isPitched = (phaseIncrement != kMaxSampleValue);

	// Match exact VoiceSample::render() amplitude convention:
	// - writingToCache writes into tempBuffer where unpitched expects s32/2 (2^30) and pitched expects s32/4 (2^29)
	// - direct output accumulates into outputBuffer with effAmp = amplitude >> (isPitched ? 2 : 1)
	if (writingToCache) {
		const float cacheScale = isPitched ? 536870912.0f : 1073741824.0f;
		for (int32_t i = 0; i < numSamples; i++) {
			float wSpec = 1.0f;
			if (inHandover && handoverSamplesRemaining_ > 0) {
				float progress = static_cast<float>(kHandoverCrossfadeSamples - handoverSamplesRemaining_)
				                 * (1.0f / static_cast<float>(kHandoverCrossfadeSamples));
				wSpec = 0.5f * (1.0f - std::cos(3.14159265f * progress));
				handoverSamplesRemaining_--;
			}
			int32_t sL = floatToInt32Saturated(outputBuf_[0][i] * wSpec, cacheScale);
			if (sampleSourceNumChannels == 2) {
				int32_t sR = floatToInt32Saturated(outputBuf_[1][i] * wSpec, cacheScale);
				destBuffer[i * 2] += sL;
				destBuffer[i * 2 + 1] += sR;
			}
			else {
				destBuffer[i] += sL;
			}
		}
	}
	else {
		int32_t effAmp = isPitched ? (amplitude >> 2) : (amplitude >> 1);
		int32_t effAmpInc = isPitched ? (amplitudeIncrement >> 2) : (amplitudeIncrement >> 1);
		for (int32_t i = 0; i < numSamples; i++) {
			float wSpec = 1.0f;
			if (inHandover && handoverSamplesRemaining_ > 0) {
				float progress = static_cast<float>(kHandoverCrossfadeSamples - handoverSamplesRemaining_)
				                 * (1.0f / static_cast<float>(kHandoverCrossfadeSamples));
				wSpec = 0.5f * (1.0f - std::cos(3.14159265f * progress));
				handoverSamplesRemaining_--;
			}
			effAmp += effAmpInc;
			int32_t sL = floatToInt32Saturated(outputBuf_[0][i] * wSpec, 2147483648.0f);
			if (sampleSourceNumChannels == 2) {
				int32_t sR = floatToInt32Saturated(outputBuf_[1][i] * wSpec, 2147483648.0f);
				if (numChannelsInDest == 2) {
					destBuffer[i * 2] = multiply_accumulate_32x32_rshift32_rounded(destBuffer[i * 2], sL, effAmp);
					destBuffer[i * 2 + 1] =
					    multiply_accumulate_32x32_rshift32_rounded(destBuffer[i * 2 + 1], sR, effAmp);
				}
				else {
					int32_t mono = (sL >> 1) + (sR >> 1);
					destBuffer[i] = multiply_accumulate_32x32_rshift32_rounded(destBuffer[i], mono, effAmp);
				}
			}
			else {
				destBuffer[i] = multiply_accumulate_32x32_rshift32_rounded(destBuffer[i], sL, effAmp);
			}
		}
	}
}

void SpectralStretcher::notifyLoopWrap(int64_t loopLengthSamples, int32_t playDirection) {
	if (loopLengthSamples > 0) {
		sourceReadPosBig_ -= (loopLengthSamples << 24) * playDirection;
	}
}
