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
#include "dsp/filter/lpladder.h"
#include "processing/engines/audio_engine.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace deluge::dsp::filter {
const int16_t resonanceThresholdsForOversampling[] = {
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, // 48
    16384, // 49
    16384, // 50
    16384,
    15500, // 52
    20735, // 14848,
    17000, // 12800, // 54
    9000,  // 4300,
    9000,  // 56
    9000,  9000,  9000,  9000,  9000,  9000,  9000,  9000,
};

const int16_t resonanceLimitTable[] = {
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, // 48
    32767, // 49
    32767, // 50
    32767,
    28415, // 30000, // 52
    20000, // 23900,
    17000, // 19000, // 54
    17000, // 19000,
    17000, // 19000, // 56
    17000, 17000, 17000, 17000, 17000, 17000, 17000, 17000,
};

q31_t LpLadderFilter::setConfig(q31_t lpfFrequency, q31_t lpfResonance, FilterMode lpfmode, q31_t lpfMorph,
                                q31_t filterGain) {
	lpfMode = lpfmode;
	morph = lpfMorph;
	// Hot transistor ladder - needs oversampling and stuff
	if (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE) {

		int32_t resonance = ONE_Q31 - (lpfResonance << 2); // Limits it
		processedResonance = ONE_Q31 - resonance;          // Always between 0 and 2. 1 represented as 1073741824

		int32_t logFreq = quickLog(lpfFrequency);

		doOversampling = false; // storageManager.devVarA;

		logFreq = std::min(logFreq, (int32_t)63 << 24);

		if (AudioEngine::cpuDireness < 14 && (logFreq >> 24) > 51) {
			int32_t resonanceThreshold = interpolateTableSigned(logFreq, 30, resonanceThresholdsForOversampling, 6);
			doOversampling = (processedResonance > resonanceThreshold);
		}

		if (doOversampling) {

			lpfFrequency >>= 1;

			logFreq -= 33554432;

			// Adjustment for how the oversampling shifts the frequency just slightly
			lpfFrequency -= (multiply_32x32_rshift32_rounded(logFreq, lpfFrequency) >> 8) * 34;
			// + (lpfFrequency >> 8) * storageManager.devVarB;

			// Enforce a max frequency. Otherwise we'll generate stuff which will cause problems for down-sampling
			// again. But only if resonance is high. If it's low, we need to be able to get the freq high, to let all
			// the HF through that we want to hear
			lpfFrequency = std::min((int32_t)39056384, lpfFrequency);

			int32_t resonanceLimit = interpolateTableSigned(logFreq, 30, resonanceLimitTable, 6);

			processedResonance = std::min(processedResonance, resonanceLimit);
		}
	}

	// Cold transistor ladder
	if ((lpfMode == FilterMode::TRANSISTOR_24DB) || (lpfMode == FilterMode::TRANSISTOR_12DB)) {
		// Some long-winded stuff to make it so if frequency goes really low, resonance goes down. This is tuned a bit,
		// but isn't perfect

		int32_t howMuchToKeep = ONE_Q31 - 1 * 33;

		int32_t resonanceUpperLimit = 510000000; // Prone to feeding back lots

		int32_t resonance = ONE_Q31 - (std::min(lpfResonance, resonanceUpperLimit) << 2); // Limits it
		resonance = multiply_32x32_rshift32_rounded(resonance, resonance) << 1;

		// ONE_Q31 - rawResonance2;
		// Always between 0 and 2. 1 represented as 1073741824
		processedResonance = ONE_Q31 - resonance;
		processedResonance = multiply_32x32_rshift32_rounded(processedResonance, howMuchToKeep) << 1;
	}

	curveFrequency(lpfFrequency);
	// for backwards compatibility, equivalent to prior lower limit on tan
	moveability = std::max(fc, (q31_t)4317840);
	// min moveability is 4317840
	//  Half ladder
	if (lpfMode == FilterMode::TRANSISTOR_12DB) {
		// Between -2 and 0. 1 represented as 1073741824
		int32_t moveabilityNegative = moveability - 1073741824;
		lpf2Feedback = multiply_32x32_rshift32_rounded(moveabilityNegative, divideBy1PlusTannedFrequency) << 1;
		lpf1Feedback = multiply_32x32_rshift32_rounded(lpf2Feedback, moveability) << 1;
		divideByTotalMoveabilityAndProcessedResonance =
		    (int64_t)67108864 * 1073741824
		    / (67108864
		       + multiply_32x32_rshift32_rounded(
		           processedResonance,
		           multiply_32x32_rshift32_rounded(moveabilityNegative,
		                                           multiply_32x32_rshift32_rounded(moveability, moveability))));
	}

	// Full ladder
	else {
		lpf3Feedback = multiply_32x32_rshift32_rounded(divideBy1PlusTannedFrequency, moveability);
		lpf2Feedback = multiply_32x32_rshift32_rounded(lpf3Feedback, moveability) << 1;
		lpf1Feedback = multiply_32x32_rshift32_rounded(lpf2Feedback, moveability) << 1;

		// 1 represented as 67108864
		int32_t onePlusThing =
		    67108864
		    + (multiply_32x32_rshift32_rounded(
		        moveability,
		        multiply_32x32_rshift32_rounded(
		            moveability, multiply_32x32_rshift32_rounded(
		                             moveability, multiply_32x32_rshift32_rounded(moveability, processedResonance)))));
		divideByTotalMoveabilityAndProcessedResonance = (q31_t)(72057594037927936.0 / (double)onePlusThing);
	}

	if (lpfMode != FilterMode::TRANSISTOR_24DB_DRIVE) { // Cold transistor ladder only
		// Extra feedback - but only if freq isn't too high. Otherwise we get aliasing
		if (tannedFrequency <= 304587486) {
			processedResonance = multiply_32x32_rshift32_rounded(processedResonance, 1150000000) << 1;
		}
		else {
			processedResonance >>= 1;
		}

		int32_t a = std::min(lpfResonance, (int32_t)536870911);
		a = 536870912 - a;
		a = multiply_32x32_rshift32(a, a) << 3;
		a = 536870912 - a;
		int32_t gainModifier = 268435456 + a;
		filterGain = multiply_32x32_rshift32(filterGain, gainModifier) << 3;
	}

	// Drive filter - increase output amplitude
	else {
		// overallOscAmplitude <<= 2;
		filterGain *= 0.8;
	}
	return filterGain;
}

[[gnu::hot]] void LpLadderFilter::doFilter(q31_t* __restrict__ startSample, q31_t* endSample, int32_t sampleIncrement) {
	const LpCoeffs c = loadCoeffs();
	const bool saturateInput = (c.morph > 0 || c.processedResonance > 510000000);
	LpLadderState localL = l;

	// Half ladder
	if (lpfMode == FilterMode::TRANSISTOR_12DB) {
		// Analog frequency drift is heavily lowpassed (~55Hz, >>7 time constant), so update per block
		q31_t noisy_m = stepNoisyMoveability(localL, c.moveability);
		q31_t* __restrict__ currentSample = startSample;
		if (saturateInput) {
			do {
				*currentSample = do12dBLPFOnSample<true>(*currentSample, localL, noisy_m, c);
				currentSample += sampleIncrement;
			} while (currentSample < endSample);
		}
		else {
			do {
				*currentSample = do12dBLPFOnSample<false>(*currentSample, localL, noisy_m, c);
				currentSample += sampleIncrement;
			} while (currentSample < endSample);
		}
	}

	// Full ladder (regular)
	else if (lpfMode == FilterMode::TRANSISTOR_24DB) {
		q31_t noisy_m = stepNoisyMoveability(localL, c.moveability);
		q31_t* __restrict__ currentSample = startSample;
		if (saturateInput) {
			do {
				*currentSample = do24dBLPFOnSample<true>(*currentSample, localL, noisy_m, c);
				currentSample += sampleIncrement;
			} while (currentSample < endSample);
		}
		else {
			do {
				*currentSample = do24dBLPFOnSample<false>(*currentSample, localL, noisy_m, c);
				currentSample += sampleIncrement;
			} while (currentSample < endSample);
		}
	}

	// Full ladder (drive)
	else if (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE) {
		if (doOversampling) {
			q31_t* __restrict__ currentSample = startSample;
			if (saturateInput) {
				do {
					doDriveLPFOnSample<true>(*currentSample, localL, c);
					q31_t outputSampleToKeep = doDriveLPFOnSample<true>(*currentSample, localL, c);
					*currentSample = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += sampleIncrement;
				} while (currentSample < endSample);
			}
			else {
				do {
					doDriveLPFOnSample<false>(*currentSample, localL, c);
					q31_t outputSampleToKeep = doDriveLPFOnSample<false>(*currentSample, localL, c);
					*currentSample = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += sampleIncrement;
				} while (currentSample < endSample);
			}
		}
		else {
			q31_t* __restrict__ currentSample = startSample;
			if (saturateInput) {
				do {
					q31_t outputSampleToKeep = doDriveLPFOnSample<true>(*currentSample, localL, c);
					*currentSample = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += sampleIncrement;
				} while (currentSample < endSample);
			}
			else {
				do {
					q31_t outputSampleToKeep = doDriveLPFOnSample<false>(*currentSample, localL, c);
					*currentSample = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += sampleIncrement;
				} while (currentSample < endSample);
			}
		}
	}
	l = localL;
}
[[gnu::hot]] void LpLadderFilter::doFilterStereo(q31_t* __restrict__ startSample, q31_t* endSample) {
	const LpCoeffs c = loadCoeffs();
	const bool saturateInput = (c.morph > 0 || c.processedResonance > 510000000);

	// Half ladder
	if (lpfMode == FilterMode::TRANSISTOR_12DB) {
		q31_t noisy_m_l = stepNoisyMoveability(l, c.moveability);
		q31_t noisy_m_r = stepNoisyMoveability(r, c.moveability);
		q31_t* __restrict__ currentSample = startSample;
		if (saturateInput) {
			LpLadderState localL = l;
			LpLadderState localR = r;
			do {
				currentSample[0] = do12dBLPFOnSample<true>(currentSample[0], localL, noisy_m_l, c);
				currentSample[1] = do12dBLPFOnSample<true>(currentSample[1], localR, noisy_m_r, c);
				currentSample += 2;
			} while (currentSample < endSample);
			l = localL;
			r = localR;
		}
		else {
#if defined(__ARM_NEON)
			// Pure linear stereo 12dB ladder in NEON (both channels simultaneously, zero NEON->ARM stalls)
			int32x2_t mem1 = {l.lpfLPF1.memory, r.lpfLPF1.memory};
			int32x2_t mem2 = {l.lpfLPF2.memory, r.lpfLPF2.memory};
			int32x2_t mem3 = {l.lpfLPF3.memory, r.lpfLPF3.memory};
			const int32x2_t vM = {noisy_m_l, noisy_m_r};
			const int32x2_t vFb1 = vdup_n_s32(c.lpf1Feedback);
			const int32x2_t vFb2 = vdup_n_s32(c.lpf2Feedback);
			const int32x2_t vDiv1p = vdup_n_s32(c.divideBy1PlusTannedFrequency);
			const int32x2_t vRes = vdup_n_s32(c.processedResonance);
			const int32x2_t vDivTotal = vdup_n_s32(c.divideByTotalMoveabilityAndProcessedResonance);

			do {
				int32x2_t vIn = vld1_s32(currentSample);
				int32x2_t fbSum = vadd_s32(
				    vadd_s32(vshl_n_s32(vqrdmulh_s32(mem1, vFb1), 1), vshl_n_s32(vqrdmulh_s32(mem2, vFb2), 1)),
				    vshl_n_s32(vqrdmulh_s32(mem3, vDiv1p), 1));
				int32x2_t fbScaled = vshl_n_s32(vqrdmulh_s32(fbSum, vRes), 2);
				int32x2_t x = vshl_n_s32(vqrdmulh_s32(vsub_s32(vIn, fbScaled), vDivTotal), 1);

				int32x2_t a = vqrdmulh_s32(vsub_s32(x, mem1), vM);
				int32x2_t b = vadd_s32(a, mem1);
				mem1 = vadd_s32(b, a);

				a = vqrdmulh_s32(vsub_s32(b, mem2), vM);
				b = vadd_s32(a, mem2);
				mem2 = vadd_s32(b, a);

				a = vqrdmulh_s32(vsub_s32(b, mem3), vM);
				int32x2_t b3 = vadd_s32(a, mem3);
				mem3 = vadd_s32(b3, a);
				int32x2_t out = vshl_n_s32(vsub_s32(vshl_n_s32(b3, 1), b), 1);

				vst1_s32(currentSample, out);
				currentSample += 2;
			} while (currentSample < endSample);

			l.lpfLPF1.memory = vget_lane_s32(mem1, 0);
			r.lpfLPF1.memory = vget_lane_s32(mem1, 1);
			l.lpfLPF2.memory = vget_lane_s32(mem2, 0);
			r.lpfLPF2.memory = vget_lane_s32(mem2, 1);
			l.lpfLPF3.memory = vget_lane_s32(mem3, 0);
			r.lpfLPF3.memory = vget_lane_s32(mem3, 1);
#else
			LpLadderState localL = l;
			LpLadderState localR = r;
			do {
				currentSample[0] = do12dBLPFOnSample<false>(currentSample[0], localL, noisy_m_l, c);
				currentSample[1] = do12dBLPFOnSample<false>(currentSample[1], localR, noisy_m_r, c);
				currentSample += 2;
			} while (currentSample < endSample);
			l = localL;
			r = localR;
#endif
		}
	}

	// Full ladder (regular)
	else if (lpfMode == FilterMode::TRANSISTOR_24DB) {
		q31_t noisy_m_l = stepNoisyMoveability(l, c.moveability);
		q31_t noisy_m_r = stepNoisyMoveability(r, c.moveability);
		q31_t* __restrict__ currentSample = startSample;
		if (saturateInput) {
			LpLadderState localL = l;
			LpLadderState localR = r;
			do {
				currentSample[0] = do24dBLPFOnSample<true>(currentSample[0], localL, noisy_m_l, c);
				currentSample[1] = do24dBLPFOnSample<true>(currentSample[1], localR, noisy_m_r, c);
				currentSample += 2;
			} while (currentSample < endSample);
			l = localL;
			r = localR;
		}
		else {
#if defined(__ARM_NEON)
			// Pure linear stereo 24dB ladder in NEON (both channels simultaneously, zero NEON->ARM stalls)
			int32x2_t mem1 = {l.lpfLPF1.memory, r.lpfLPF1.memory};
			int32x2_t mem2 = {l.lpfLPF2.memory, r.lpfLPF2.memory};
			int32x2_t mem3 = {l.lpfLPF3.memory, r.lpfLPF3.memory};
			int32x2_t mem4 = {l.lpfLPF4.memory, r.lpfLPF4.memory};
			const int32x2_t vM = {noisy_m_l, noisy_m_r};
			const int32x2_t vFb1 = vdup_n_s32(c.lpf1Feedback);
			const int32x2_t vFb2 = vdup_n_s32(c.lpf2Feedback);
			const int32x2_t vFb3 = vdup_n_s32(c.lpf3Feedback);
			const int32x2_t vDiv1p = vdup_n_s32(c.divideBy1PlusTannedFrequency);
			const int32x2_t vRes = vdup_n_s32(c.processedResonance);
			const int32x2_t vDivTotal = vdup_n_s32(c.divideByTotalMoveabilityAndProcessedResonance);

			do {
				int32x2_t vIn = vld1_s32(currentSample);
				int32x2_t fbSum = vadd_s32(
				    vadd_s32(vshr_n_s32(vqrdmulh_s32(mem1, vFb1), 1), vshr_n_s32(vqrdmulh_s32(mem2, vFb2), 1)),
				    vadd_s32(vshr_n_s32(vqrdmulh_s32(mem3, vFb3), 1), vshr_n_s32(vqrdmulh_s32(mem4, vDiv1p), 1)));
				fbSum = vshl_n_s32(fbSum, 2);

				int32x2_t fbScaled = vshl_n_s32(vqrdmulh_s32(fbSum, vRes), 2);
				int32x2_t x = vshl_n_s32(vqrdmulh_s32(vsub_s32(vIn, fbScaled), vDivTotal), 1);

				int32x2_t a = vqrdmulh_s32(vsub_s32(x, mem1), vM);
				int32x2_t b = vadd_s32(a, mem1);
				mem1 = vadd_s32(b, a);

				a = vqrdmulh_s32(vsub_s32(b, mem2), vM);
				b = vadd_s32(a, mem2);
				mem2 = vadd_s32(b, a);

				a = vqrdmulh_s32(vsub_s32(b, mem3), vM);
				b = vadd_s32(a, mem3);
				mem3 = vadd_s32(b, a);

				a = vqrdmulh_s32(vsub_s32(b, mem4), vM);
				b = vadd_s32(a, mem4);
				mem4 = vadd_s32(b, a);

				vst1_s32(currentSample, vshl_n_s32(b, 1));
				currentSample += 2;
			} while (currentSample < endSample);

			l.lpfLPF1.memory = vget_lane_s32(mem1, 0);
			r.lpfLPF1.memory = vget_lane_s32(mem1, 1);
			l.lpfLPF2.memory = vget_lane_s32(mem2, 0);
			r.lpfLPF2.memory = vget_lane_s32(mem2, 1);
			l.lpfLPF3.memory = vget_lane_s32(mem3, 0);
			r.lpfLPF3.memory = vget_lane_s32(mem3, 1);
			l.lpfLPF4.memory = vget_lane_s32(mem4, 0);
			r.lpfLPF4.memory = vget_lane_s32(mem4, 1);
#else
			LpLadderState localL = l;
			LpLadderState localR = r;
			do {
				currentSample[0] = do24dBLPFOnSample<false>(currentSample[0], localL, noisy_m_l, c);
				currentSample[1] = do24dBLPFOnSample<false>(currentSample[1], localR, noisy_m_r, c);
				currentSample += 2;
			} while (currentSample < endSample);
			l = localL;
			r = localR;
#endif
		}
	}

	// Full ladder (drive)
	else if (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE) {
		LpLadderState localL = l;
		LpLadderState localR = r;
		if (doOversampling) {
			q31_t* __restrict__ currentSample = startSample;
			if (saturateInput) {
				do {
					doDriveLPFOnSample<true>(currentSample[0], localL, c);
					q31_t outputSampleToKeep = doDriveLPFOnSample<true>(currentSample[0], localL, c);
					currentSample[0] = getTanHUnknown(outputSampleToKeep, 4);

					doDriveLPFOnSample<true>(currentSample[1], localR, c);
					outputSampleToKeep = doDriveLPFOnSample<true>(currentSample[1], localR, c);
					currentSample[1] = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += 2;
				} while (currentSample < endSample);
			}
			else {
				do {
					doDriveLPFOnSample<false>(currentSample[0], localL, c);
					q31_t outputSampleToKeep = doDriveLPFOnSample<false>(currentSample[0], localL, c);
					currentSample[0] = getTanHUnknown(outputSampleToKeep, 4);

					doDriveLPFOnSample<false>(currentSample[1], localR, c);
					outputSampleToKeep = doDriveLPFOnSample<false>(currentSample[1], localR, c);
					currentSample[1] = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += 2;
				} while (currentSample < endSample);
			}
		}
		else {
			q31_t* __restrict__ currentSample = startSample;
			if (saturateInput) {
				do {
					q31_t outputSampleToKeep = doDriveLPFOnSample<true>(currentSample[0], localL, c);
					currentSample[0] = getTanHUnknown(outputSampleToKeep, 4);

					outputSampleToKeep = doDriveLPFOnSample<true>(currentSample[1], localR, c);
					currentSample[1] = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += 2;
				} while (currentSample < endSample);
			}
			else {
				do {
					q31_t outputSampleToKeep = doDriveLPFOnSample<false>(currentSample[0], localL, c);
					currentSample[0] = getTanHUnknown(outputSampleToKeep, 4);

					outputSampleToKeep = doDriveLPFOnSample<false>(currentSample[1], localR, c);
					currentSample[1] = getTanHUnknown(outputSampleToKeep, 4);
					currentSample += 2;
				} while (currentSample < endSample);
			}
		}
		l = localL;
		r = localR;
	}
}
template <bool SaturateInput>
[[gnu::always_inline]] inline q31_t LpLadderFilter::do12dBLPFOnSample(q31_t input, LpLadderState& state,
                                                                      q31_t noisy_m, const LpCoeffs& c) {
	q31_t feedbacksSum = state.lpfLPF1.getFeedbackOutput(c.lpf1Feedback)
	                     + state.lpfLPF2.getFeedbackOutput(c.lpf2Feedback)
	                     + state.lpfLPF3.getFeedbackOutput(c.divideBy1PlusTannedFrequency);
	q31_t x = scaleInput<SaturateInput>(input, feedbacksSum, c);

	return state.lpfLPF3.doAPF(state.lpfLPF2.doFilter(state.lpfLPF1.doFilter(x, noisy_m), noisy_m), noisy_m) << 1;
}
template <bool SaturateInput>
[[gnu::always_inline]] inline q31_t LpLadderFilter::do24dBLPFOnSample(q31_t input, LpLadderState& state,
                                                                      q31_t noisy_m, const LpCoeffs& c) {
	q31_t feedbacksSum = (state.lpfLPF1.getFeedbackOutputWithoutLshift(c.lpf1Feedback)
	                      + state.lpfLPF2.getFeedbackOutputWithoutLshift(c.lpf2Feedback)
	                      + state.lpfLPF3.getFeedbackOutputWithoutLshift(c.lpf3Feedback)
	                      + state.lpfLPF4.getFeedbackOutputWithoutLshift(c.divideBy1PlusTannedFrequency))
	                     << 2;

	q31_t x = scaleInput<SaturateInput>(input, feedbacksSum, c);

	return state.lpfLPF4.doFilter(
	           state.lpfLPF3.doFilter(state.lpfLPF2.doFilter(state.lpfLPF1.doFilter(x, noisy_m), noisy_m), noisy_m),
	           noisy_m)
	       << 1;
}

template <bool SaturateInput>
[[gnu::always_inline]] inline q31_t LpLadderFilter::doDriveLPFOnSample(q31_t input, LpLadderState& state,
                                                                       const LpCoeffs& c) {
	// For drive filter, apply heavily lowpassed noise to the filter frequency for analog character
	q31_t noisy_m = stepNoisyMoveability(state, c.moveability);

	q31_t feedbacksSum = (state.lpfLPF1.getFeedbackOutputWithoutLshift(c.lpf1Feedback)
	                      + state.lpfLPF2.getFeedbackOutputWithoutLshift(c.lpf2Feedback)
	                      + state.lpfLPF3.getFeedbackOutputWithoutLshift(c.lpf3Feedback)
	                      + state.lpfLPF4.getFeedbackOutputWithoutLshift(c.divideBy1PlusTannedFrequency))
	                     << 2;

	// Saturate feedback
	feedbacksSum = getTanHUnknown(feedbacksSum, 7);

	// We don't saturate the input anymore, because that's the place where we'd get the most aliasing!
	q31_t x = scaleInput<SaturateInput>(input, feedbacksSum, c);

	q31_t a = state.lpfLPF1.doFilter(x, noisy_m);
	q31_t b = state.lpfLPF2.doFilter(a, noisy_m);
	q31_t cStage = state.lpfLPF3.doFilter(b, noisy_m);
	q31_t d = state.lpfLPF4.doFilter(cStage, noisy_m) << 1;

	return d;
}
} // namespace deluge::dsp::filter
