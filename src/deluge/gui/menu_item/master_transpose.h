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
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

namespace deluge::gui::menu_item {
class MasterTranspose final : public Transpose {
public:
	MasterTranspose(l10n::String newName, l10n::String title)
	    : Transpose(newName, title, deluge::modulation::params::LOCAL_PITCH_ADJUST) {}

	void readCurrentValue() override {
		this->setValue((int32_t)soundEditor.currentSound->transpose * 100 + soundEditor.currentSound->cents);
	}

	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		int32_t currentValue = this->getValue() + 25600;

		int32_t semitones = (currentValue + 50) / 100;
		int32_t cents = currentValue - semitones * 100;
		int32_t transpose = semitones - 256;

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
					soundDrum->transpose = transpose;
					soundDrum->setCents(cents);

					char modelStackMemoryForSoundDrum[MODEL_STACK_MAX_SIZE];
					ModelStackWithThreeMainThings* modelStackForSoundDrum =
					    getModelStackFromSoundDrum(modelStackMemoryForSoundDrum, soundDrum);
					if (modelStackForSoundDrum != nullptr) {
						soundDrum->recalculateAllVoicePhaseIncrements(modelStackForSoundDrum->addSoundFlags());
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			soundEditor.currentSound->transpose = transpose;
			soundEditor.currentSound->setCents(cents);

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithSoundFlags* modelStack = soundEditor.getCurrentModelStack(modelStackMemory)->addSoundFlags();
			soundEditor.currentSound->recalculateAllVoicePhaseIncrements(modelStack);
		}
	}
};
} // namespace deluge::gui::menu_item
