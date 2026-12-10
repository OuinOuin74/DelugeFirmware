/*
 * Copyright (c) 2014-2024 Synthstrom Audible Limited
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
#include "gui/menu_item/firmware/version.h"
#include "extern.h"
#include "gui/ui_timer_manager.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/voice/voice_vector.h"
#include "processing/engines/audio_engine.h"
#include "util/functions.h"
#include <cstring>

extern uint16_t batteryMV;

namespace deluge::gui::menu_item::firmware {

namespace {
constexpr uint32_t kDiagnosticRefreshIntervalMs = 250;

uint32_t getFreeInternalRAMKB() {
	auto& region = GeneralMemoryAllocator::get().regions[MEMORY_REGION_INTERNAL];
	uint32_t freeBytes = 0;
	int32_t numRecords = region.emptySpaces.getNumElements();
	for (int32_t i = 0; i < numRecords; i++) {
		freeBytes += static_cast<EmptySpaceRecord*>(region.emptySpaces.getElementAddress(i))->length;
	}
	return freeBytes >> 10;
}
} // namespace

void Version::startDiagnosticPad(int32_t x) {
	if (x < 12 || x > 15) {
		return;
	}
	activeDiagnosticPadX_ = static_cast<int8_t>(x);
	lastDiagnosticText_[0] = '\0';
	updateDiagnosticPopup(true);

	// PIC firmware version is constant, so no timer needed while holding x == 13
	if (x != 13) {
		uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kDiagnosticRefreshIntervalMs);
	}
	else {
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	}
}

void Version::stopDiagnosticPad(int32_t x) {
	if (activeDiagnosticPadX_ < 0) {
		return;
	}
	if (x >= 0 && x != activeDiagnosticPadX_) {
		return;
	}
	activeDiagnosticPadX_ = -1;
	lastDiagnosticText_[0] = '\0';
	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	display->cancelPopup();
}

ActionResult Version::timerCallback() {
	if (activeDiagnosticPadX_ < 12 || activeDiagnosticPadX_ > 15 || activeDiagnosticPadX_ == 13) {
		return ActionResult::DEALT_WITH;
	}
	updateDiagnosticPopup(false);
	uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kDiagnosticRefreshIntervalMs);
	return ActionResult::DEALT_WITH;
}

void Version::updateDiagnosticPopup(bool force) {
	char buffer[20] = {0};
	char numBuf[12] = {0};
	bool isOLED = display->haveOLED();

	switch (activeDiagnosticPadX_) {
	case 15:
		intToString(static_cast<int32_t>(getFreeInternalRAMKB()), numBuf);
		if (isOLED) {
			strcpy(buffer, "RAM: ");
			strcat(buffer, numBuf);
			strcat(buffer, " KB");
		}
		else {
			strcpy(buffer, numBuf);
		}
		break;

	case 14:
		intToString(AudioEngine::activeVoices.getNumElements(), numBuf);
		if (isOLED) {
			strcpy(buffer, "Voices: ");
			strcat(buffer, numBuf);
		}
		else {
			strcpy(buffer, numBuf);
		}
		break;

	case 13:
		intToString(picFirmwareVersion, numBuf);
		if (isOLED) {
			strcpy(buffer, "PIC: ");
			strcat(buffer, numBuf);
		}
		else {
			strcpy(buffer, numBuf);
		}
		break;

	case 12:
		intToString(batteryMV, numBuf);
		strcpy(buffer, numBuf);
		if (isOLED) {
			strcat(buffer, " mV");
		}
		break;

	default:
		return;
	}

	if (force || strcmp(buffer, lastDiagnosticText_) != 0) {
		strcpy(lastDiagnosticText_, buffer);
		display->popupText(buffer, DisplayPopupType::GENERAL);
	}
}

} // namespace deluge::gui::menu_item::firmware
