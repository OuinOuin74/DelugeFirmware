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
#include "dsp/filter/hpladder.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace deluge::dsp::filter {

q31_t HpLadderFilter::setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph,
                                q31_t filterGain) {
	int32_t extraFeedback = 1200000000;
	morph_ = lpfMorph;
	curveFrequency(hpfFrequency);

	int32_t resonanceUpperLimit = 536870911;
	int32_t resonance = ONE_Q31 - (std::min(hpfResonance, resonanceUpperLimit) << 2); // Limits it

	resonance = multiply_32x32_rshift32_rounded(resonance, resonance) << 1;

	// ONE_Q31 - rawResonance2; // Always between 0 and 2. 1 represented as 1073741824
	hpfProcessedResonance = ONE_Q31 - resonance;

	hpfProcessedResonance = std::max(hpfProcessedResonance, (int32_t)134217728); // Set minimum resonance amount

	int32_t hpfProcessedResonanceUnaltered = hpfProcessedResonance;

	// Extra feedback
	hpfProcessedResonance = multiply_32x32_rshift32(hpfProcessedResonance, extraFeedback) << 1;

	hpfDivideByProcessedResonance = (q31_t)(2147483648.0 / (double)(hpfProcessedResonance >> (23)));

	// 1 = 536870912
	int32_t moveabilityTimesProcessedResonance = multiply_32x32_rshift32(hpfProcessedResonanceUnaltered, fc);

	// 1 = 268435456
	int32_t moveabilitySquaredTimesProcessedResonance = multiply_32x32_rshift32(moveabilityTimesProcessedResonance, fc);

	hpfHPF3Feedback = -multiply_32x32_rshift32_rounded(fc, divideBy1PlusTannedFrequency);
	hpfLPF1Feedback = divideBy1PlusTannedFrequency >> 1;

	uint32_t toDivideBy =
	    ((int32_t)268435456 - (moveabilityTimesProcessedResonance >> 1) + moveabilitySquaredTimesProcessedResonance);
	divideByTotalMoveability = (int32_t)((double)hpfProcessedResonance * 67108864.0 / (double)toDivideBy);

	hpfDoAntialiasing = (hpfProcessedResonance > 900000000);

	// Adjust volume for HPF resonance
	q31_t rawResonance = std::min(hpfResonance, (q31_t)ONE_Q31 >> 2) << 2;
	q31_t squared = multiply_32x32_rshift32(rawResonance, rawResonance) << 1;

	// Make bigger to have more of a volume cut happen at high resonance
	squared = (multiply_32x32_rshift32(squared, squared) >> 4) * 19;
	filterGain = multiply_32x32_rshift32(filterGain, ONE_Q31 - squared) << 1;

	return filterGain;
}
template <int SaturationMode, bool HasMorph>
void HpLadderFilter::doFilterLoop(q31_t* __restrict__ startSample, q31_t* endSample, int32_t sampleIncrement,
                                  q31_t fixedFc) {
	const HpCoeffs c = loadCoeffs();
	HPLadderState localL = l;
	q31_t* __restrict__ currentSample = startSample;
	q31_t lastA = 0;
	do {
		*currentSample = doHPF<SaturationMode, HasMorph>(*currentSample, localL, fixedFc, lastA, c);
		currentSample += sampleIncrement;
	} while (currentSample < endSample);
	if constexpr (SaturationMode < 2) {
		localL.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(lastA) + 2147483648u;
	}
	l = localL;
}

template <int SaturationMode, bool HasMorph>
void HpLadderFilter::doFilterStereoLoop(q31_t* __restrict__ startSample, q31_t* endSample, q31_t fixedFc) {
	const HpCoeffs c = loadCoeffs();
#if defined(__ARM_NEON)
	if constexpr (SaturationMode == 0) {
		// Pure linear stereo HP ladder in NEON (both channels simultaneously, zero NEON->ARM stalls)
		q31_t* __restrict__ currentSample = startSample;
		int32x2_t memHPF1 = {l.hpfHPF1.memory, r.hpfHPF1.memory};
		int32x2_t memLPF1 = {l.hpfLPF1.memory, r.hpfLPF1.memory};
		int32x2_t memHPF3 = {l.hpfHPF3.memory, r.hpfHPF3.memory};
		int32x2_t memDC = {l.dcBlocker.memory, r.dcBlocker.memory};

		const int32x2_t vFc = vdup_n_s32(fixedFc);
		const int32x2_t vMorph = vdup_n_s32(c.morph);
		// FM cannot take cutoff below 0 or the one-pole stages become unstable and run off to a huge DC offset.
		const int32x2_t vLowerLimit = vdup_n_s32(0);
		const int32x2_t vDcBlockerFc = vdup_n_s32(1530000); // tan(pi * 10Hz / 44100Hz), q31
		const int32x2_t vHpf3Fb = vdup_n_s32(c.hpfHPF3Feedback);
		const int32x2_t vLpf1Fb = vdup_n_s32(c.hpfLPF1Feedback);
		const int32x2_t vDivTotal = vdup_n_s32(c.divideByTotalMoveability);
		const int32x2_t vDivRes = vdup_n_s32(c.hpfDivideByProcessedResonance);

		int32x2_t lastA = vdup_n_s32(0);
		do {
			int32x2_t vIn = vld1_s32(currentSample);
			int32x2_t vTempFc = vFc;
			if constexpr (HasMorph) {
				int32x2_t vDelta = vshr_n_s32(vqrdmulh_s32(vshl_n_s32(vIn, 4), vMorph), 1);
				vTempFc = vmax_s32(vadd_s32(vFc, vDelta), vLowerLimit);
			}

			// firstHPFOutput = input - state.hpfHPF1.doFilter(input, temp_fc)
			int32x2_t a1 = vqrdmulh_s32(vsub_s32(vIn, memHPF1), vTempFc);
			int32x2_t b1 = vadd_s32(a1, memHPF1);
			memHPF1 = vadd_s32(b1, a1);
			int32x2_t firstHPF = vsub_s32(vIn, b1);

			// feedbacksValue = hpfHPF3.getFeedbackOutput + hpfLPF1.getFeedbackOutput
			int32x2_t fb =
			    vadd_s32(vshl_n_s32(vqrdmulh_s32(memHPF3, vHpf3Fb), 1), vshl_n_s32(vqrdmulh_s32(memLPF1, vLpf1Fb), 1));

			// a = multiply_32x32_rshift32_rounded(divideByTotalMoveability, firstHPFOutput + feedbacksValue) << 5
			int32x2_t vA = vshl_n_s32(vqrdmulh_s32(vDivTotal, vadd_s32(firstHPF, fb)), 4);
			lastA = vA;

			// state.hpfLPF1.doFilter(a - state.hpfHPF3.doFilter(a, temp_fc), temp_fc)
			int32x2_t a3 = vqrdmulh_s32(vsub_s32(vA, memHPF3), vTempFc);
			int32x2_t b3 = vadd_s32(a3, memHPF3);
			memHPF3 = vadd_s32(b3, a3);

			int32x2_t lpfIn = vsub_s32(vA, b3);
			int32x2_t a2 = vqrdmulh_s32(vsub_s32(lpfIn, memLPF1), vTempFc);
			int32x2_t b2 = vadd_s32(a2, memLPF1);
			memLPF1 = vadd_s32(b2, a2);

			// Normalization: multiply_32x32_rshift32_rounded(a, hpfDivideByProcessedResonance) << 7
			int32x2_t vOut = vshl_n_s32(vqrdmulh_s32(vA, vDivRes), 6);

			// Remove asymmetric DC offset produced by one-sided FM opening of the cutoff.
			if constexpr (HasMorph) {
				int32x2_t aDc = vqrdmulh_s32(vsub_s32(vOut, memDC), vDcBlockerFc);
				int32x2_t bDc = vadd_s32(aDc, memDC);
				memDC = vadd_s32(bDc, aDc);
				vOut = vsub_s32(vOut, bDc);
			}

			vst1_s32(currentSample, vOut);
			currentSample += 2;
		} while (currentSample < endSample);

		l.hpfHPF1.memory = vget_lane_s32(memHPF1, 0);
		r.hpfHPF1.memory = vget_lane_s32(memHPF1, 1);
		l.hpfLPF1.memory = vget_lane_s32(memLPF1, 0);
		r.hpfLPF1.memory = vget_lane_s32(memLPF1, 1);
		l.hpfHPF3.memory = vget_lane_s32(memHPF3, 0);
		r.hpfHPF3.memory = vget_lane_s32(memHPF3, 1);
		if constexpr (HasMorph) {
			l.dcBlocker.memory = vget_lane_s32(memDC, 0);
			r.dcBlocker.memory = vget_lane_s32(memDC, 1);
		}
		l.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(vget_lane_s32(lastA, 0)) + 2147483648u;
		r.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(vget_lane_s32(lastA, 1)) + 2147483648u;
		return;
	}
#endif
	HPLadderState localL = l;
	HPLadderState localR = r;
	q31_t* __restrict__ currentSample = startSample;
	q31_t lastAL = 0;
	q31_t lastAR = 0;
	do {
		currentSample[0] = doHPF<SaturationMode, HasMorph>(currentSample[0], localL, fixedFc, lastAL, c);
		currentSample[1] = doHPF<SaturationMode, HasMorph>(currentSample[1], localR, fixedFc, lastAR, c);
		currentSample += 2;
	} while (currentSample < endSample);
	if constexpr (SaturationMode < 2) {
		localL.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(lastAL) + 2147483648u;
		localR.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(lastAR) + 2147483648u;
	}
	l = localL;
	r = localR;
}

[[gnu::hot]] void HpLadderFilter::doFilter(q31_t* __restrict__ startSample, q31_t* endSample, int32_t sampleIncrement) {
	constexpr q31_t lower_limit = 0;
	const q31_t fixedFc = std::max(fc, lower_limit);
	const bool hasMorph = (morph_ != 0);

	if (hpfProcessedResonance > 900000000) {
		if (hasMorph) {
			doFilterLoop<2, true>(startSample, endSample, sampleIncrement, fixedFc);
		}
		else {
			doFilterLoop<2, false>(startSample, endSample, sampleIncrement, fixedFc);
		}
	}
	else if (hpfProcessedResonance > 750000000) {
		if (hasMorph) {
			doFilterLoop<1, true>(startSample, endSample, sampleIncrement, fixedFc);
		}
		else {
			doFilterLoop<1, false>(startSample, endSample, sampleIncrement, fixedFc);
		}
	}
	else {
		if (hasMorph) {
			doFilterLoop<0, true>(startSample, endSample, sampleIncrement, fixedFc);
		}
		else {
			doFilterLoop<0, false>(startSample, endSample, sampleIncrement, fixedFc);
		}
	}
}
// filter an interleaved stereo buffer
[[gnu::hot]] void HpLadderFilter::doFilterStereo(q31_t* __restrict__ startSample, q31_t* endSample) {
	constexpr q31_t lower_limit = 0;
	const q31_t fixedFc = std::max(fc, lower_limit);
	const bool hasMorph = (morph_ != 0);

	if (hpfProcessedResonance > 900000000) {
		if (hasMorph) {
			doFilterStereoLoop<2, true>(startSample, endSample, fixedFc);
		}
		else {
			doFilterStereoLoop<2, false>(startSample, endSample, fixedFc);
		}
	}
	else if (hpfProcessedResonance > 750000000) {
		if (hasMorph) {
			doFilterStereoLoop<1, true>(startSample, endSample, fixedFc);
		}
		else {
			doFilterStereoLoop<1, false>(startSample, endSample, fixedFc);
		}
	}
	else {
		if (hasMorph) {
			doFilterStereoLoop<0, true>(startSample, endSample, fixedFc);
		}
		else {
			doFilterStereoLoop<0, false>(startSample, endSample, fixedFc);
		}
	}
}
template <int SaturationMode, bool HasMorph>
[[gnu::always_inline]] inline q31_t HpLadderFilter::doHPF(q31_t input, HPLadderState& state, q31_t fixedFc,
                                                          q31_t& lastA, const HpCoeffs& c) {
	// The FM can't take the cutoff below 0. A negative cutoff makes the one-pole stages unstable and they grow away
	// from their input instead of following it.
	q31_t temp_fc = fixedFc;
	if constexpr (HasMorph) {
		constexpr q31_t lower_limit = 0;
		temp_fc = std::max(multiply_accumulate_32x32_rshift32_rounded(c.fc, input << 4, c.morph), lower_limit);
	}

	q31_t firstHPFOutput = input - state.hpfHPF1.doFilter(input, temp_fc);

	q31_t feedbacksValue =
	    state.hpfHPF3.getFeedbackOutput(c.hpfHPF3Feedback) + state.hpfLPF1.getFeedbackOutput(c.hpfLPF1Feedback);

	q31_t a = multiply_32x32_rshift32_rounded(c.divideByTotalMoveability, firstHPFOutput + feedbacksValue) << (4 + 1);

	// Only saturate / anti-alias if lots of resonance (hoisted at block level)
	if constexpr (SaturationMode == 2) {
		a = getTanHAntialiased(a, &state.hpfLastWorkingValue, 1);
	}
	else {
		lastA = a;
		if constexpr (SaturationMode == 1) {
			a = getTanHUnknown(a, 2);
		}
	}

	state.hpfLPF1.doFilter(a - state.hpfHPF3.doFilter(a, temp_fc), temp_fc);

	// Normalization
	a = multiply_32x32_rshift32_rounded(a, c.hpfDivideByProcessedResonance) << (8 - 1);

	// The FM opens the cutoff on one half of the wave only, so the stages follow that half's peaks and the output sits
	// off centre by about as much. Take that out with a fixed 10 Hz highpass well below the audible range.
	if constexpr (HasMorph) {
		constexpr q31_t dc_blocker_fc = 1530000; // tan(pi * 10Hz / 44100Hz), q31
		a -= state.dcBlocker.doFilter(a, dc_blocker_fc);
	}

	return a;
}
} // namespace deluge::dsp::filter
