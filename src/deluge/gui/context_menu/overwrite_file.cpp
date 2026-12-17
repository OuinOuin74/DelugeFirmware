/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "gui/context_menu/overwrite_file.h"
#include "gui/context_menu/save_song_or_instrument.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/save/save_ui.h"
#include "hid/display/display.h"

namespace deluge::gui::context_menu {
OverwriteFile overwriteFile{};

char const* OverwriteFile::getTitle() {
	using enum l10n::String;
	return l10n::get(STRING_FOR_OVERWRITE_QMARK);
}

Sized<char const**> OverwriteFile::getOptions() {
	using enum l10n::String;
	if (display->haveOLED()) {
		static char const* options[] = {l10n::get(STRING_FOR_OK), l10n::get(STRING_FOR_NEW_VERSION)};
		return {options, 2};
	}
	else {
		static char const* options[] = {l10n::get(STRING_FOR_OVERWRITE), l10n::get(STRING_FOR_NEW_VERSION)};
		return {options, 2};
	}
}

bool OverwriteFile::isCurrentOptionAvailable() {
	if (currentOption == 1) {
		return (currentSaveUI == &saveSongUI);
	}
	return true;
}

bool OverwriteFile::acceptCurrentOption() {
	openedDirectlyFromSave = false;
	if (currentOption == 1 && currentSaveUI == &saveSongUI) {
		saveSongUI.incrementFilenameForNewVersion();
		if (getUIUpOneLevel() == &saveSongOrInstrument) {
			display->setNextTransitionDirection(-1);
			closeUI(&saveSongOrInstrument);
			return true;
		}
		return false;
	}

	bool dealtWith = currentSaveUI->performSave(true);

	return dealtWith;
}

ActionResult OverwriteFile::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	if (b == deluge::hid::button::BACK && on && !currentUIMode && openedDirectlyFromSave
	    && currentSaveUI == &saveSongUI) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		openedDirectlyFromSave = false;
		display->setNextTransitionDirection(-1);
		saveSongUI.close();
		return ActionResult::DEALT_WITH;
	}
	return ContextMenuForSaving::buttonAction(b, on, inCardRoutine);
}

ActionResult OverwriteFile::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (velocity && !currentUIMode && openedDirectlyFromSave && currentSaveUI == &saveSongUI) {
		openedDirectlyFromSave = false;
	}
	return ContextMenuForSaving::padAction(x, y, velocity);
}
} // namespace deluge::gui::context_menu
