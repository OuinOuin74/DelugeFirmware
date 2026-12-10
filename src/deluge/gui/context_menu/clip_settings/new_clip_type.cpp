/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "gui/context_menu/clip_settings/new_clip_type.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/display/display.h"
#include "storage/flash_storage.h"
#include <cstddef>

namespace deluge::gui::context_menu::clip_settings {

constexpr size_t kNumValues = 5;

NewClipType newClipType{};

char const* NewClipType::getTitle() {
	static char const* title = "New Clip Type";
	return title;
}

Sized<char const**> NewClipType::getOptions() {
	static const char* optionsls[] = {
	    "Audio", // audio
	    "Synth", // synth
	    "Kit",   // kit
	    "MIDI",  // midi
	    "CV",    // cv
	};
	return {optionsls, kNumValues};
}

bool NewClipType::setupAndCheckAvailability() {
	currentUIMode = UI_MODE_CREATING_CLIP;

	if (FlashStorage::defaultUseLastClipType && sessionView.lastTypeCreated != OutputType::NONE) {
		toCreate = sessionView.lastTypeCreated;
	}
	else {
		toCreate = FlashStorage::defaultNewClipType;
	}

	updateSelectedOption();

	indicator_leds::blinkLed(IndicatorLED::BACK);

	if (display->haveOLED()) {
		scrollPos = std::min<int32_t>(currentOption, static_cast<int32_t>(kNumValues) - 2);
	}

	return true;
}

void NewClipType::updateSelectedOption() {
	switch (toCreate) {
	case OutputType::AUDIO:
		currentOption = 0;
		break;
	case OutputType::SYNTH:
		currentOption = 1;
		break;
	case OutputType::KIT:
		currentOption = 2;
		break;
	case OutputType::MIDI_OUT:
		currentOption = 3;
		break;
	case OutputType::CV:
		currentOption = 4;
		break;
	default:
		currentOption = 1;
		toCreate = OutputType::SYNTH;
		break;
	}
	blinkLedForOption(currentOption);
}

void NewClipType::selectEncoderAction(int8_t offset) {
	int32_t optionSelectedBeforeEncoderAction = currentOption;
	ContextMenu::selectEncoderAction(offset);
	if (currentOption != optionSelectedBeforeEncoderAction) {
		disableLedForOption(optionSelectedBeforeEncoderAction);
		updateOutputToCreate();
		blinkLedForOption(currentOption);
	}
}

void NewClipType::updateOutputToCreate() {
	if (currentOption == 0) {
		toCreate = OutputType::AUDIO;
	}
	else if (currentOption == 1) {
		toCreate = OutputType::SYNTH;
	}
	else if (currentOption == 2) {
		toCreate = OutputType::KIT;
	}
	else if (currentOption == 3) {
		toCreate = OutputType::MIDI_OUT;
	}
	else if (currentOption == 4) {
		toCreate = OutputType::CV;
	}
}

void NewClipType::stopAllBlinkingLeds() {
	indicator_leds::setLedState(IndicatorLED::BACK, false, false);
	indicator_leds::setLedState(IndicatorLED::SYNTH, false, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false, false);
	indicator_leds::setLedState(IndicatorLED::CV, false, false);
}

bool NewClipType::acceptCurrentOption() {
	updateOutputToCreate();
	stopAllBlinkingLeds();
	display->setNextTransitionDirection(-1);
	close();
	sessionView.gridFinishNewTrackClipCreation(gridX, gridY, targetSection, toCreate, false);
	return true;
}

ActionResult NewClipType::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	// Releasing the pad that initiated track creation confirms the currently selected clip type
	if (!velocity && x == gridX && y == gridY) {
		updateOutputToCreate();
		stopAllBlinkingLeds();
		display->setNextTransitionDirection(-1);
		close();
		sessionView.gridFinishNewTrackClipCreation(gridX, gridY, targetSection, toCreate, true);
		return ActionResult::DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

ActionResult NewClipType::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (!on) {
		if (b == SELECT_ENC || b == BACK || b == SYNTH || b == KIT || b == MIDI || b == CV) {
			return ActionResult::DEALT_WITH;
		}
		return ActionResult::NOT_DEALT_WITH;
	}

	if (inCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	if (b == SELECT_ENC) {
		acceptCurrentOption();
		return ActionResult::DEALT_WITH;
	}

	if (b == BACK) {
		stopAllBlinkingLeds();
		display->setNextTransitionDirection(-1);
		close();
		sessionView.gridCancelNewTrackClipCreation();
		return ActionResult::DEALT_WITH;
	}

	OutputType chosen = OutputType::NONE;
	if (b == SYNTH) {
		chosen = OutputType::SYNTH;
	}
	else if (b == KIT) {
		chosen = OutputType::KIT;
	}
	else if (b == MIDI) {
		chosen = OutputType::MIDI_OUT;
	}
	else if (b == CV) {
		chosen = OutputType::CV;
	}
	else {
		return ActionResult::NOT_DEALT_WITH;
	}

	toCreate = chosen;
	stopAllBlinkingLeds();
	display->setNextTransitionDirection(-1);
	close();
	sessionView.gridFinishNewTrackClipCreation(gridX, gridY, targetSection, chosen, false);
	return ActionResult::DEALT_WITH;
}

indicator_leds::LED NewClipType::getLedFromOption(int32_t option) {
	if (option == 0) {
		return IndicatorLED::CROSS_SCREEN_EDIT;
	}
	else if (option == 1) {
		return IndicatorLED::SYNTH;
	}
	else if (option == 2) {
		return IndicatorLED::KIT;
	}
	else if (option == 3) {
		return IndicatorLED::MIDI;
	}
	else {
		return IndicatorLED::CV;
	}
}

void NewClipType::disableLedForOption(int32_t option) {
	if (option == 0) {
		return; // nothing to do for audio
	}
	indicator_leds::setLedState(getLedFromOption(option), false, false);
}

void NewClipType::blinkLedForOption(int32_t option) {
	if (option == 0) {
		return; // nothing to do for audio
	}
	indicator_leds::blinkLed(getLedFromOption(option));
}

} // namespace deluge::gui::context_menu::clip_settings
