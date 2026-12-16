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

#include "model/consequence/consequence_section_reorder.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include <algorithm>
#include <utility>

void ConsequenceSectionReorder::swapSections(Song& song, uint8_t firstSection, uint8_t secondSection) {
	auto swapSectionNumber = [firstSection, secondSection](auto& section) {
		if (section == firstSection || section == secondSection) {
			section = (section == firstSection) ? secondSection : firstSection;
		}
	};

	for (int32_t clipIndex = 0; clipIndex < song.sessionClips.getNumElements(); ++clipIndex) {
		swapSectionNumber(song.sessionClips.getClipAtIndex(clipIndex)->section);
	}
	// Repeat counts, MIDI launch commands and colours follow the section's clips.
	std::swap(song.sections[firstSection], song.sections[secondSection]);
	// Special armed-section values (254 and 255) are not section IDs and stay unchanged.
	swapSectionNumber(session.lastSectionArmed);
}

void ConsequenceSectionReorder::moveSection(Song& song, uint8_t fromSection, uint8_t toSection) {
	while (fromSection != toSection) {
		auto nextSection = static_cast<uint8_t>(fromSection + (fromSection < toSection ? 1 : -1));
		swapSections(song, fromSection, nextSection);
		fromSection = nextSection;
	}
}

Error ConsequenceSectionReorder::revert(TimeType time, ModelStack* modelStack) {
	if (time == TimeType::BEFORE) {
		moveSection(*modelStack->song, secondSection_, firstSection_);
	}
	else {
		moveSection(*modelStack->song, firstSection_, secondSection_);
	}
	// Keep the destination visible without moving a viewport that already shows it.
	int32_t destinationSection = (time == TimeType::BEFORE) ? firstSection_ : secondSection_;
	auto minimumScroll = std::max<int32_t>(0, destinationSection - kDisplayHeight + 1);
	auto maximumScroll = std::min<int32_t>(destinationSection, kMaxNumSections - kDisplayHeight);
	modelStack->song->songGridScrollY =
	    std::clamp<int32_t>(modelStack->song->songGridScrollY, minimumScroll, maximumScroll);
	return Error::NONE;
}
