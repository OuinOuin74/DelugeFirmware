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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/source/transpose.h"
#include "gui/ui/sound_editor.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "storage/multi_range/multisample_range.h"

namespace deluge::gui::menu_item::sample {
class Transpose final : public source::Transpose, public FormattedTitle {
public:
	Transpose(l10n::String name, l10n::String title_format_str, int32_t newP)
	    : source::Transpose(name, newP), FormattedTitle(title_format_str) {}

	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }

	void readCurrentValue() override {
		int32_t transpose = 0;
		int32_t cents = 0;
		if ((soundEditor.currentMultiRange != nullptr) && soundEditor.currentSound->getSynthMode() != SynthMode::FM
		    && soundEditor.currentSource->oscType == OscType::SAMPLE) {
			transpose = (static_cast<MultisampleRange*>(soundEditor.currentMultiRange))->sampleHolder.transpose;
			cents = (static_cast<MultisampleRange*>(soundEditor.currentMultiRange))->sampleHolder.cents;
		}
		else {
			transpose = soundEditor.currentSource->transpose;
			cents = soundEditor.currentSource->cents;
		}
		this->setValue(transpose * 100 + cents);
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
					Source& source = soundDrum->sources[soundEditor.currentSourceIndex];

					if (source.ranges.getNumElements() > 0 && soundDrum->getSynthMode() != SynthMode::FM
					    && source.oscType == OscType::SAMPLE) {
						auto* multisampleRange = static_cast<MultisampleRange*>(source.ranges.getElement(0));
						multisampleRange->sampleHolder.transpose = transpose;
						multisampleRange->sampleHolder.setCents(cents);
					}
					else {
						source.transpose = transpose;
						source.setCents(cents);
					}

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
			if ((soundEditor.currentMultiRange != nullptr) && soundEditor.currentSound->getSynthMode() != SynthMode::FM
			    && soundEditor.currentSource->oscType == OscType::SAMPLE) {
				(static_cast<MultisampleRange*>(soundEditor.currentMultiRange))->sampleHolder.transpose = transpose;
				(static_cast<MultisampleRange*>(soundEditor.currentMultiRange))->sampleHolder.setCents(cents);
			}
			else {
				soundEditor.currentSource->transpose = transpose;
				soundEditor.currentSource->setCents(cents);
			}

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithSoundFlags* modelStack = soundEditor.getCurrentModelStack(modelStackMemory)->addSoundFlags();

			soundEditor.currentSound->recalculateAllVoicePhaseIncrements(modelStack);
		}
	}

	MenuPermission checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
	                                             ::MultiRange** currentRange) override {

		if (!isRelevant(modControllable, whichThing)) {
			return MenuPermission::NO;
		}

		Sound* sound = static_cast<Sound*>(modControllable);
		Source* source = &sound->sources[whichThing];

		if (sound->getSynthMode() == SynthMode::FM
		    || (source->oscType != OscType::SAMPLE && source->oscType != OscType::WAVETABLE)) {
			return MenuPermission::YES;
		}

		return soundEditor.checkPermissionToBeginSessionForRangeSpecificParam(sound, whichThing, true, currentRange);
	}

	bool isRangeDependent() override { return true; }
};
} // namespace deluge::gui::menu_item::sample
