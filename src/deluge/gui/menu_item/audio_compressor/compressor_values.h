#pragma once
#include "definitions_cxx.hpp"
#include "gui/menu_item/integer.h"
#include "gui/ui/sound_editor.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound_drum.h"
#include "util/fixedpoint.h"

namespace deluge::gui::menu_item::audio_compressor {
class Attack final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override {
		auto value = (uint64_t)soundEditor.currentModControllable->compressor.getAttack();
		this->setValue(value >> 24);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto value = this->getValue();
		if (value < kMaxKnobPos) {
			q31_t knobPos = lshiftAndSaturate<24>(value);

			// If affect-entire button held, do whole kit
			if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

				Kit* kit = getCurrentKit();

				for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
					if (thisDrum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
						soundDrum->compressor.setAttack(knobPos);
					}
				}
			}
			// Or, the normal case of just one sound
			else {
				soundEditor.currentModControllable->compressor.setAttack(knobPos);
			}
		}
	}
	int32_t getDisplayValue() override { return soundEditor.currentModControllable->compressor.getAttackMS(); }
	const char* getUnit() override { return " MS"; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxKnobPos; }
};
class Release final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override {
		auto value = (uint64_t)soundEditor.currentModControllable->compressor.getRelease();
		this->setValue(value >> 24);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto value = this->getValue();
		if (value < kMaxKnobPos) {
			q31_t knobPos = lshiftAndSaturate<24>(value);

			// If affect-entire button held, do whole kit
			if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

				Kit* kit = getCurrentKit();

				for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
					if (thisDrum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
						soundDrum->compressor.setRelease(knobPos);
					}
				}
			}
			// Or, the normal case of just one sound
			else {
				soundEditor.currentModControllable->compressor.setRelease(knobPos);
			}
		}
	}
	int32_t getDisplayValue() override { return soundEditor.currentModControllable->compressor.getReleaseMS(); }
	const char* getUnit() override { return " MS"; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxKnobPos; }
};
class Ratio final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override {
		auto value = (uint64_t)soundEditor.currentModControllable->compressor.getRatio();
		this->setValue(value >> 24);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto value = this->getValue();
		if (value < kMaxKnobPos) {
			q31_t knobPos = lshiftAndSaturate<24>(value);

			// If affect-entire button held, do whole kit
			if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

				Kit* kit = getCurrentKit();

				for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
					if (thisDrum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
						soundDrum->compressor.setRatio(knobPos);
					}
				}
			}
			// Or, the normal case of just one sound
			else {
				soundEditor.currentModControllable->compressor.setRatio(knobPos);
			}
		}
	}
	int32_t getDisplayValue() override { return soundEditor.currentModControllable->compressor.getRatioForDisplay(); }
	const char* getUnit() override { return " : 1"; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxKnobPos; }
};
class SideHPF final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override {
		auto value = (uint64_t)soundEditor.currentModControllable->compressor.getSidechain();
		this->setValue(value >> 24);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto value = this->getValue();
		if (value < kMaxKnobPos) {
			q31_t knobPos = lshiftAndSaturate<24>(value);

			// If affect-entire button held, do whole kit
			if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

				Kit* kit = getCurrentKit();

				for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
					if (thisDrum->type == DrumType::SOUND) {
						auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
						soundDrum->compressor.setSidechain(knobPos);
					}
				}
			}
			// Or, the normal case of just one sound
			else {
				soundEditor.currentModControllable->compressor.setSidechain(knobPos);
			}
		}
	}
	int32_t getDisplayValue() override {
		return soundEditor.currentModControllable->compressor.getSidechainForDisplay();
	}
	const char* getUnit() override { return " HZ"; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxKnobPos; }
};
} // namespace deluge::gui::menu_item::audio_compressor
