/*
 * Copyright (c) 2014-2023 Synthstrom Audible Limited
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
#include "gui/menu_item/transpose.h"
#include "gui/ui/sound_editor.h"
#include "model/model_stack.h"
#include "processing/sound/sound.h"

namespace deluge::gui::menu_item {
class MasterTranspose final : public Transpose {
public:
	MasterTranspose(l10n::String newName, l10n::String title)
	    : Transpose(newName, title, deluge::modulation::params::LOCAL_PITCH_ADJUST) {}

	void readCurrentValue() override {
		this->setValue((int32_t)soundEditor.currentSound->transpose * 100 + soundEditor.currentSound->cents);
	}

	void writeCurrentValue() override {
		int32_t currentValue = this->getValue() + 25600;

		int32_t semitones = (currentValue + 50) / 100;
		int32_t cents = currentValue - semitones * 100;

		soundEditor.currentSound->transpose = semitones - 256;
		soundEditor.currentSound->setCents(cents);

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithSoundFlags* modelStack = soundEditor.getCurrentModelStack(modelStackMemory)->addSoundFlags();
		soundEditor.currentSound->recalculateAllVoicePhaseIncrements(modelStack);
	}
};
} // namespace deluge::gui::menu_item
