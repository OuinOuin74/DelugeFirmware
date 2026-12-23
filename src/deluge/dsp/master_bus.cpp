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
#include "dsp/master_bus.h"

#include "dsp/compressor/glue_compressor.h"
#include "dsp/limiter/brickwall_limiter.h"

namespace deluge::dsp {
namespace {

GlueCompressor masterGlueCompressor;
BrickwallLimiter masterBrickwallLimiter;

// Whether each stage ran on the previous window, so toggling on resets cleanly from rest.
bool masterGlueRunning = false;
bool masterLimiterRunning = false;

} // namespace

void renderMasterGlue(StereoSample* buffer, int32_t numSamples, bool enabled) {
	if (!enabled) {
		masterGlueRunning = false;
		return;
	}
	if (!masterGlueRunning) {
		masterGlueCompressor.reset();
		masterGlueRunning = true;
	}
	masterGlueCompressor.render(buffer, numSamples);
}

void renderMasterLimiter(StereoSample* buffer, int32_t numSamples, bool enabled) {
	if (!enabled) {
		masterLimiterRunning = false;
		return;
	}
	if (!masterLimiterRunning) {
		masterBrickwallLimiter.reset();
		masterLimiterRunning = true;
	}
	masterBrickwallLimiter.render(buffer, numSamples);
}

void resetMasterBus() {
	masterGlueCompressor.reset();
	masterBrickwallLimiter.reset();
}

} // namespace deluge::dsp
