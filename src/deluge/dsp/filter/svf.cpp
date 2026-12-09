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
#include "dsp/filter/svf.h"

namespace deluge::dsp::filter {
[[gnu::hot]] void SVFilter::doFilter(q31_t* __restrict__ startSample, q31_t* endSample, int32_t sampleIncrememt) {
	const SVFCoeffs c = loadCoeffs();
	q31_t* __restrict__ currentSample = startSample;
	q31_t low = l.low;
	q31_t band = l.band;
	if (band_mode) {
		if (c.c_low == 0) {
			do {
				*currentSample = doSVF<SVFOutputMode::BandHigh>(*currentSample, low, band, c);
				currentSample += sampleIncrememt;
			} while (currentSample < endSample);
		}
		else {
			do {
				*currentSample = doSVF<SVFOutputMode::BandLow>(*currentSample, low, band, c);
				currentSample += sampleIncrememt;
			} while (currentSample < endSample);
		}
	}
	else {
		do {
			*currentSample = doSVF<SVFOutputMode::Notch>(*currentSample, low, band, c);
			currentSample += sampleIncrememt;
		} while (currentSample < endSample);
	}
	l.low = low;
	l.band = band;
}
[[gnu::hot]] void SVFilter::doFilterStereo(q31_t* __restrict__ startSample, q31_t* endSample) {
	const SVFCoeffs c = loadCoeffs();
	q31_t* __restrict__ currentSample = startSample;
	q31_t lowL = l.low;
	q31_t bandL = l.band;
	q31_t lowR = r.low;
	q31_t bandR = r.band;
	if (band_mode) {
		if (c.c_low == 0) {
			do {
				currentSample[0] = doSVF<SVFOutputMode::BandHigh>(currentSample[0], lowL, bandL, c);
				currentSample[1] = doSVF<SVFOutputMode::BandHigh>(currentSample[1], lowR, bandR, c);
				currentSample += 2;
			} while (currentSample < endSample);
		}
		else {
			do {
				currentSample[0] = doSVF<SVFOutputMode::BandLow>(currentSample[0], lowL, bandL, c);
				currentSample[1] = doSVF<SVFOutputMode::BandLow>(currentSample[1], lowR, bandR, c);
				currentSample += 2;
			} while (currentSample < endSample);
		}
	}
	else {
		do {
			currentSample[0] = doSVF<SVFOutputMode::Notch>(currentSample[0], lowL, bandL, c);
			currentSample[1] = doSVF<SVFOutputMode::Notch>(currentSample[1], lowR, bandR, c);
			currentSample += 2;
		} while (currentSample < endSample);
	}
	l.low = lowL;
	l.band = bandL;
	r.low = lowR;
	r.band = bandR;
}

q31_t SVFilter::setConfig(q31_t freq, q31_t res, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain) {
	curveFrequency(freq);
	// multiply by 1.25 to loosely correct for equivalency to ladders
	// Caused by the actual svf cutoff being sin inverse of this fc
	constexpr q31_t POINT_25 = ONE_Q31 * 0.25;
	fc = fc + multiply_32x32_rshift32(fc, POINT_25);

	band_mode = (lpfMode == FilterMode::SVF_BAND);
	// raw resonance is 0 - 536870896 (2^28ish, don't know where it comes from)
	// Multiply by 4 to bring it to the q31 0-1 range
	q = (ONE_Q31 - 4 * (res));
	in = (q >> 1) + (ONE_Q31 >> 1);
	// squared q is a better match for the ladders
	// also the input scale needs to be sqrt(q) for the level compensation to work so it's a win win
	q = multiply_32x32_rshift32_rounded(q, q) << 1;

	// note - the if statements are to avoid overflow issues
	// do not remove
	constexpr q31_t ONE_HALF = ONE_Q31 >> 1;
	if (band_mode) {
		if (lpfMorph > (ONE_HALF)) {
			lpfMorph = 2 * (lpfMorph - (ONE_HALF));
			c_low = 0;
			c_band = ONE_Q31 - lpfMorph;
			c_high = lpfMorph;
		}
		else {
			lpfMorph = 2 * lpfMorph;
			c_low = ONE_Q31 - lpfMorph;
			c_band = lpfMorph;
			c_high = 0;
		}
	}
	else {
		c_low = ONE_Q31 - lpfMorph;
		c_high = lpfMorph;
		c_band = 0;
	}
	return filterGain;
}

template <SVFilter::SVFOutputMode Mode>
[[gnu::always_inline]] inline q31_t SVFilter::doSVF(int32_t input, q31_t& low, q31_t& band, const SVFCoeffs& c) {
	input = multiply_32x32_rshift32(c.in, input);

	low = low + 2 * multiply_32x32_rshift32(band, c.fc);
	q31_t high = input - low - 2 * multiply_32x32_rshift32(band, c.q);
	band = 2 * multiply_32x32_rshift32(high, c.fc) + band;

	// saturate band feedback
	band = getTanHUnknown(band, 3);

	q31_t lowi = low;
	q31_t highi = high;
	q31_t bandi = band;
	// double sample to increase the cutoff frequency
	low = low + 2 * multiply_32x32_rshift32(band, c.fc);
	high = input - low - 2 * multiply_32x32_rshift32(band, c.q);
	band = 2 * multiply_32x32_rshift32(high, c.fc) + band;

	q31_t result;
	if constexpr (Mode == SVFOutputMode::Notch) {
		result = multiply_32x32_rshift32_rounded(lowi + low, c.c_low);
		result = multiply_accumulate_32x32_rshift32_rounded(result, highi + high, c.c_high);
	}
	else if constexpr (Mode == SVFOutputMode::BandLow) {
		result = multiply_32x32_rshift32_rounded(lowi + low, c.c_low);
		result = multiply_accumulate_32x32_rshift32_rounded(result, bandi + band, c.c_band);
	}
	else { // BandHigh
		result = multiply_32x32_rshift32_rounded(highi + high, c.c_high);
		result = multiply_accumulate_32x32_rshift32_rounded(result, bandi + band, c.c_band);
	}

	// saturate band feedback
	band = getTanHUnknown(band, 3);
	// compensate for division by two on each multiply
	// then multiply by 1.5 to match ladders
	return 3 * result;
}
} // namespace deluge::dsp::filter
