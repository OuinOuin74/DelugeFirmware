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

#pragma once

#include "model/consequence/consequence.h"
#include <cstdint>

class Song;

// A confirmed placement is a sequence of adjacent swaps between the start and end rows.
class ConsequenceSectionReorder final : public Consequence {
public:
	ConsequenceSectionReorder(uint8_t firstSection, uint8_t secondSection)
	    : firstSection_(firstSection), secondSection_(secondSection) {}
	Error revert(TimeType time, ModelStack* modelStack) override;
	static void moveSection(Song& song, uint8_t fromSection, uint8_t toSection);
	static void swapSections(Song& song, uint8_t firstSection, uint8_t secondSection);

private:
	uint8_t firstSection_;
	uint8_t secondSection_;
};
