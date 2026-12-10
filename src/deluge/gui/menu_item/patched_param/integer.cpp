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
#include "integer.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound_drum.h"
#include "util/d_string.h"
#include <cstring>

namespace deluge::gui::menu_item::patched_param {
void Integer::readCurrentValue() {
	this->setValue(
	    (((int64_t)soundEditor.currentParamManager->getPatchedParamSet()->getValue(getP()) + 2147483648) * kMaxMenuValue
	     + 2147483648)
	    >> 32);
}

void Integer::writeCurrentValue() {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* modelStack = getModelStack(modelStackMemory);
	int32_t value = getFinalValue();

	// If affect-entire button held, do whole kit
	if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
		Kit* kit = getCurrentKit();
		for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
			if (thisDrum->type == DrumType::SOUND) {
				auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
				char modelStackMemoryForSoundDrum[MODEL_STACK_MAX_SIZE];
				if (auto* ms = getModelStackFromSoundDrum(modelStackMemoryForSoundDrum, soundDrum)) {
					ModelStackWithAutoParam* modelStackForSoundDrum = ms->getPatchedAutoParamFromId(getP());
					modelStackForSoundDrum->autoParam->setCurrentValueInResponseToUserInput(value,
					                                                                        modelStackForSoundDrum);
				}
			}
		}
	}
	// Or, the normal case of just one sound
	else {
		modelStack->autoParam->setCurrentValueInResponseToUserInput(value, modelStack);
	}

	// send midi follow feedback
	int32_t knobPos = modelStack->paramCollection->paramValueToKnobPos(value, modelStack);
	view.sendMidiFollowFeedback(modelStack, knobPos);

	if (getRootUI() == &automationView) {
		int32_t p = modelStack->paramId;
		modulation::params::Kind kind = modelStack->paramCollection->getParamKind();
		automationView.possiblyRefreshAutomationEditorGrid(getCurrentClip(), kind, p);
	}

	//((ParamManagerBase*)soundEditor.currentParamManager)->setPatchedParamValue(getP(), getFinalValue(), 0xFFFFFFFF, 0,
	// soundEditor.currentSound, currentSong, getCurrentClip(), true, true);
}

int32_t Integer::getFinalValue() {
	if (this->getValue() == kMaxMenuValue) {
		return 2147483647;
	}
	else if (this->getValue() == kMinMenuValue) {
		return -2147483648;
	}
	else {
		return (uint32_t)this->getValue() * (2147483648 / kMidMenuValue) - 2147483648;
	}
}

void Integer::renderSubmenuItemTypeForOled(int32_t yPixel) {
	DEF_STACK_STRING_BUF(paramValue, 10);
	paramValue.appendInt(getParamValue());

	char padded[12];
	size_t len = paramValue.size();
	size_t pad = (len < 3) ? (3 - len) : 0;
	std::memset(padded, ' ', pad);
	std::memcpy(padded + pad, paramValue.c_str(), len + 1);

	int32_t startX = getSubmenuItemTypeRenderValueStart();
	deluge::hid::display::OLED::drawString(padded, startX, yPixel, deluge::hid::display::OLED::oledMainImage[0],
	                                       OLED_MAIN_WIDTH_PIXELS, kTextSpacingX, kTextSpacingY);
}

} // namespace deluge::gui::menu_item::patched_param
