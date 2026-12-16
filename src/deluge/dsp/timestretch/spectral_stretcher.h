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

#include "definitions_cxx.hpp"
#include "signalsmith-stretch/signalsmith-stretch.h"
#include <cstdint>

class Cluster;
class Sample;
class SamplePlaybackGuide;

/// Real-time spectral time-stretcher backed by Signalsmith Stretch (MIT).
/// Uses a small SDRAM pool of pre-configured instances, incremental zero-spike startup warmup,
/// smooth raised-cosine handover from the zero-latency native attack head, and closed-loop sync.
class SpectralStretcher {
public:
	static constexpr int32_t kMaxSlots = 4;
	static constexpr int32_t kBlockSamples = 4096;
	static constexpr int32_t kIntervalSamples = 1024;
	static constexpr int32_t kHandoverCrossfadeSamples = 256;
	static constexpr int32_t kMaxInputPerCall = 1024;
	static constexpr int32_t kNumPrefetchClusters = 4;

	/// Acquire a pooled SpectralStretcher configured for `numChannels` (1 or 2).
	/// Returns nullptr if pool is exhausted or SDRAM headroom is low (caller falls back to Classic).
	static SpectralStretcher* acquire(int32_t numChannels);

	/// Return this instance to the pool and release all held cluster reasons.
	void release();

	/// Initialize spectral playback aligned to `startSamplePosBig` (40.24 fixed-point).
	void start(Sample* sample, SamplePlaybackGuide* guide, int64_t startSamplePosBig, uint64_t combinedIncrement,
	           int32_t phaseIncrement, int32_t playDirection, LoopType loopingType, int32_t priorityRating);

	/// True once startup warmup has completed and the spectral output is sample-aligned.
	[[nodiscard]] bool isWarmedUp() const { return warmupSamplesRemaining_ == 0; }

	/// True once both warmup and the raised-cosine handover crossfade have completed.
	/// After this point the native classic play-heads are no longer needed.
	[[nodiscard]] bool isFullyActive() const {
		return warmupSamplesRemaining_ == 0 && handoverSamplesRemaining_ == 0;
	}

	/// True during the raised-cosine crossfade from native attack head into spectral output.
	[[nodiscard]] bool isInHandover() const {
		return warmupSamplesRemaining_ == 0 && handoverSamplesRemaining_ > 0;
	}

	[[nodiscard]] int32_t getWarmupSamplesRemaining() const { return warmupSamplesRemaining_; }
	[[nodiscard]] int32_t getHandoverSamplesRemaining() const { return handoverSamplesRemaining_; }

	/// Current handover crossfade gain (0..1) for the native head at `samplesOffset` samples from now.
	[[nodiscard]] float getNativeHandoverGainAt(int32_t samplesOffset = 0) const;

	/// Advance spectral warmup by `numSamples` output samples (discarding pre-roll output).
	void stepWarmup(Sample* sample, SamplePlaybackGuide* guide, int64_t nominalSamplePosBigAfter, int32_t numSamples,
	                uint64_t combinedIncrement, int32_t phaseIncrement, int32_t playDirection, LoopType loopingType,
	                int32_t priorityRating);

	/// Render `numSamples` spectral output samples, either blending during handover or rendering full scale.
	/// Matches exact VoiceSample::render() output and SampleCache amplitude conventions.
	void render(int32_t* __restrict__ destBuffer, Sample* sample, SamplePlaybackGuide* guide,
	            int64_t& nominalSamplePosBig, int32_t numSamples, int32_t sampleSourceNumChannels,
	            int32_t numChannelsInDest, uint64_t combinedIncrement, int32_t phaseIncrement, int32_t playDirection,
	            LoopType loopingType, int32_t priorityRating, bool writingToCache, int32_t amplitude,
	            int32_t amplitudeIncrement);

	/// Called when non-synced looping wraps `samplePosBig` back to loop start.
	void notifyLoopWrap(int64_t loopLengthSamples, int32_t playDirection);

	/// Release all cluster lookahead reasons held by this stretcher.
	void unassignPrefetchClusters();

private:
	SpectralStretcher() : stretch_(0x13572468L) {}

	bool ensureConfigured(int32_t numChannels);
	void updateTranspose(int32_t phaseIncrement);
	int32_t computeInputCount(Sample* sample, SamplePlaybackGuide* guide, int64_t nominalSamplePosBigAfter,
	                          uint64_t combinedIncrement, int32_t playDirection, LoopType loopingType);
	void readSourceBlock(Sample* sample, SamplePlaybackGuide* guide, int64_t startSampleIdx, int32_t count,
	                     int32_t playDirection, LoopType loopingType, int32_t priorityRating, float* outL, float* outR);
	void updatePrefetchClusters(Sample* sample, int64_t sampleIdx, int32_t playDirection, int32_t priorityRating);

	signalsmith::stretch::SignalsmithStretch<float> stretch_;
	int32_t configuredChannels_{0};
	bool inUse_{false};

	int64_t sourceReadPosBig_{0};
	int32_t warmupSamplesRemaining_{0};
	int32_t handoverSamplesRemaining_{0};
	int32_t lastPhaseIncrement_{0};

	Cluster* prefetchClusters_[kNumPrefetchClusters]{};

	// Pre-allocated SDRAM scratch buffers (avoiding stack usage inside audio callbacks)
	float inputBuf_[2][kMaxInputPerCall]{};
	float outputBuf_[2][SSI_TX_BUFFER_NUM_SAMPLES]{};
};
