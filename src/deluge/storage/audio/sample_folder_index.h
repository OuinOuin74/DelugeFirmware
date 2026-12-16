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

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

extern "C" {
#include "fatfs/ff.h"
}

/// Finds sample files quickly when many are loaded from one folder, as for a multisample preset with a hundred zones.
///
/// FatFs finds a file by searching its folder from the start, a sector at a time, and for such a preset that search is
/// most of the loading time. This reads the folder through once instead, and remembers where each file starts and how
/// big it is.
///
/// It's only ever a shortcut: when find() returns nothing, the caller opens the file the normal way. It's only used to
/// find sample files, never for writing. And it forgets everything whenever anything is written to the card or the card
/// is removed or inserted (sdCardChangeCount, in diskio.c), so it can't point to where a file used to be.
class SampleFolderIndex {
public:
	std::optional<FilePointer> find(char const* filePath);
	void clear();

	static constexpr bool canLookUp(char const* fileName) {
		char const* c = fileName;
		for (; *c; c++) {
			unsigned char ch = *c;
			if (ch < ' ' || ch > '~') {
				return false; // Control characters, and anything not ASCII
			}
			switch (ch) {
			case '\\': // FatFs takes this as a folder separator
			case '*':
			case ':':
			case '<':
			case '>':
			case '|':
			case '"':
			case '?': // Also what f_readdir() gives for a name it can't read
				return false;
			default:
				break;
			}
		}
		return c != fileName && c[-1] != '.' && c[-1] != ' ';
	}

	static constexpr size_t kMaxFolders = 4;
	static constexpr size_t kMaxPathLength = 256;
	static constexpr uint32_t kMaxEntriesToRead = 4096;
	static constexpr size_t kMaxMemoryPerFolder = 64 * 1024;

	static constexpr uint32_t kHitsToPayOff = 2;
	static constexpr uint32_t kMinLookupsBeforeIndexing = 2;
	static constexpr uint32_t kMaxLookupsBeforeIndexing = 64;

	class Space {
	public:
		constexpr Space(size_t start, size_t blockSize)
		    : entriesEnd_{start}, namesStart_{blockSize < start ? start : blockSize}, blockSize_{namesStart_} {}

		constexpr std::optional<uint16_t> take(size_t entrySize, size_t namesSize) {
			if (namesStart_ - entriesEnd_ < entrySize + namesSize
			    || blockSize_ - namesStart_ + namesSize > UINT16_MAX) {
				return std::nullopt;
			}
			entriesEnd_ += entrySize;
			namesStart_ -= namesSize;
			return static_cast<uint16_t>(blockSize_ - namesStart_);
		}

	private:
		size_t entriesEnd_;
		size_t namesStart_;
		size_t blockSize_;
	};

private:
	struct Entry {
		FilePointer filePointer;
		uint16_t longName; ///< Distances back from the end of the Entry's block to the names
		uint16_t shortName;
	};
	struct Folder;
	class Block;

	Folder* findFolder(char const* path, size_t pathLength);
	Folder* indexFolder(char const* path);
	void forget(size_t slot);
	void blockStolen(Block* block);
	void folderLost(Folder const& folder);
	void indexingDidNotPay();

	std::array<Folder*, kMaxFolders> folders_{};
	char lastFolderLookedUp_[kMaxPathLength] = {};
	uint32_t lookupsInARow_ = 0; ///< Of files in lastFolderLookedUp_
	uint32_t lookupsBeforeIndexing_ = kMinLookupsBeforeIndexing;
	uint32_t useCounter_ = 0;
};

extern SampleFolderIndex sampleFolderIndex;
