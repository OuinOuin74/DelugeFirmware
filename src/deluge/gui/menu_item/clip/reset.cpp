/*
 * Copyright (c) 2014-2024 Synthstrom Audible Limited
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
#include "gui/menu_item/clip/reset.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/global_effectable/global_effectable_for_clip.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "util/functions.h"

namespace params = deluge::modulation::params;

namespace deluge::gui::menu_item::clip {

namespace {

void resetParam(ModelStackWithThreeMainThings* modelStack, ParamCollectionSummary* summary, ParamSet* paramSet,
                int32_t p, int32_t defaultValue) {
	ModelStackWithParamCollection* msCollection = modelStack->addParamCollection(paramSet, summary);
	ModelStackWithAutoParam* msAutoParam = msCollection->addAutoParam(p, &paramSet->params[p]);
	paramSet->params[p].deleteAutomation(nullptr, msAutoParam, true);
	paramSet->params[p].setCurrentValueWithNoReversionOrRecording(msAutoParam, defaultValue);
}

void resetModControllableMixAndFX(ModControllableAudio* modControllable, ParamManagerForTimeline* paramManager) {
	modControllable->endStutter(paramManager);
	modControllable->stutterer.sync = 7;
	modControllable->clippingAmount = 0;

	modControllable->setModFXType(ModFXType::NONE);
	if (modControllable->modFXBuffer) {
		delugeDealloc(modControllable->modFXBuffer);
		modControllable->modFXBuffer = nullptr;
	}
	if (modControllable->modFXGrainBuffer) {
		delugeDealloc(modControllable->modFXGrainBuffer);
		modControllable->modFXGrainBuffer = nullptr;
	}
	modControllable->clearModFXMemory();

	modControllable->delay.discardBuffers();
	modControllable->delay.pingPong = true;
	modControllable->delay.analog = false;
	modControllable->delay.syncType = SYNC_TYPE_EVEN;
	if (currentSong) {
		modControllable->delay.syncLevel =
		    static_cast<SyncLevel>(8 - (currentSong->insideWorldTickMagnitude + currentSong->insideWorldTickMagnitudeOffsetFromBPM));
	}
	else {
		modControllable->delay.syncLevel = static_cast<SyncLevel>(8 - FlashStorage::defaultMagnitude);
	}

	modControllable->compressor.setup(5 << 24, 5 << 24, 0, 64 << 24, 0, 1.35f);
	modControllable->compressor.reset();

	modControllable->sidechain.attack =
	    getParamFromUserValue(util::to_underlying(params::STATIC_SIDECHAIN_ATTACK), 7);
	modControllable->sidechain.release =
	    getParamFromUserValue(util::to_underlying(params::STATIC_SIDECHAIN_RELEASE), 28);
	modControllable->sidechain.syncType = SYNC_TYPE_EVEN;
	if (currentSong) {
		modControllable->sidechain.syncLevel =
		    static_cast<SyncLevel>(7 - (currentSong->insideWorldTickMagnitude + currentSong->insideWorldTickMagnitudeOffsetFromBPM));
	}
	else {
		modControllable->sidechain.syncLevel = static_cast<SyncLevel>(7 - FlashStorage::defaultMagnitude);
	}

	modControllable->withoutTrebleL = 0;
	modControllable->bassOnlyL = 0;
	modControllable->withoutTrebleR = 0;
	modControllable->bassOnlyR = 0;
}

void resetSharedUnpatchedMixAndFX(ModelStackWithThreeMainThings* modelStack, ParamCollectionSummary* summary,
                                  UnpatchedParamSet* unpatchedParams) {
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_BASS, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_TREBLE, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_BASS_FREQ, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_TREBLE_FREQ, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_STUTTER_RATE, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_MOD_FX_OFFSET, 0);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_SAMPLE_RATE_REDUCTION, NEGATIVE_ONE_Q31);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_BITCRUSHING, NEGATIVE_ONE_Q31);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_SIDECHAIN_SHAPE, -601295438);
	resetParam(modelStack, summary, unpatchedParams, params::UNPATCHED_COMPRESSOR_THRESHOLD, 0);
}

void resetSoundMixAndFX(Sound* sound, ParamManagerForTimeline* paramManager,
                        ModelStackWithThreeMainThings* modelStack) {
	resetModControllableMixAndFX(sound, paramManager);
	sound->sideChainSendLevel = 0;

	ParamCollectionSummary* unpatchedSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	resetSharedUnpatchedMixAndFX(modelStack, unpatchedSummary, unpatchedParams);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_MOD_FX_FEEDBACK, 0);

	ParamCollectionSummary* patchedSummary = paramManager->getPatchedParamSetSummary();
	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_VOLUME_POST_FX,
	           getParamFromUserValue(params::GLOBAL_VOLUME_POST_FX, 40));
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_VOLUME_POST_REVERB_SEND, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_PAN, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_FOLD, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_REVERB_AMOUNT, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_DELAY_RATE, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_DELAY_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_MOD_FX_DEPTH, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_MOD_FX_RATE, 0);

	// Remove sidechain volume ducking patch cable(s) while preserving all non-sidechain modulation cables
	ParamCollectionSummary* cableSummary = paramManager->getPatchCableSetSummary();
	PatchCableSet* patchCableSet = paramManager->getPatchCableSet();
	ModelStackWithParamCollection* msCables = modelStack->addParamCollection(patchCableSet, cableSummary);
	for (int32_t c = patchCableSet->numPatchCables - 1; c >= 0; c--) {
		if (patchCableSet->patchCables[c].from == PatchSource::SIDECHAIN) {
			patchCableSet->deletePatchCable(msCables, c);
		}
	}

	sound->patcher.performInitialPatching(sound, paramManager);
	soundEditor.markInstrumentAsEdited();
}

void resetGlobalEffectableMixAndFX(GlobalEffectableForClip* globalEffectable, ParamManagerForTimeline* paramManager,
                                   ModelStackWithThreeMainThings* modelStack, bool isAudioClip) {
	resetModControllableMixAndFX(globalEffectable, paramManager);
	globalEffectable->lpfMode = FilterMode::TRANSISTOR_24DB;
	globalEffectable->hpfMode = FilterMode::HPLADDER;
	globalEffectable->filterRoute = FilterRoute::HIGH_TO_LOW;

	ParamCollectionSummary* unpatchedSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	resetSharedUnpatchedMixAndFX(modelStack, unpatchedSummary, unpatchedParams);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_MOD_FX_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_MOD_FX_RATE, -536870912);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_MOD_FX_DEPTH, 0);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_DELAY_RATE, 0);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_DELAY_AMOUNT, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_REVERB_SEND_AMOUNT, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_PAN, 0);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_VOLUME,
	           isAudioClip ? -536870912 : 889516852);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_SIDECHAIN_VOLUME, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_LPF_FREQ, ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_LPF_RES, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_LPF_MORPH, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_HPF_FREQ, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_HPF_RES, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_HPF_MORPH, NEGATIVE_ONE_Q31);

	if (!isAudioClip) {
		soundEditor.markInstrumentAsEdited();
	}
}

void resetBendRanges(ParamManagerForTimeline* paramManager, Output* output) {
	if (ExpressionParamSet* expr = paramManager->getExpressionParamSet()) {
		expr->bendRanges[BEND_RANGE_MAIN] = FlashStorage::defaultBendRange[BEND_RANGE_MAIN];
		expr->bendRanges[BEND_RANGE_FINGER_LEVEL] = FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL];
	}
	if (output && (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV)) {
		NonAudioInstrument* nonAudio = static_cast<NonAudioInstrument*>(output);
		nonAudio->cachedBendRanges[BEND_RANGE_MAIN] = FlashStorage::defaultBendRange[BEND_RANGE_MAIN];
		nonAudio->cachedBendRanges[BEND_RANGE_FINGER_LEVEL] = FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL];
	}
}

void resetSoundOther(Sound* sound, ParamManagerForTimeline* paramManager, ModelStackWithThreeMainThings* modelStack) {
	sound->unassignAllVoices();

	bool isKitRow = soundEditor.editingKitRow();

	for (int32_t s = 0; s < kNumSources; s++) {
		Source& src = sound->sources[s];
		if (src.oscType != OscType::SAMPLE && src.oscType != OscType::WAVETABLE) {
			src.oscType = (s == 0) ? OscType::SAW : OscType::SQUARE;
		}
		src.transpose = 0;
		src.setCents(0);
		src.repeatMode = SampleRepeatMode::CUT;
		src.timeStretchAmount = 0;
		src.sampleControls.reversed = false;
		src.sampleControls.pitchAndSpeedAreIndependent = false;
		src.sampleControls.interpolationMode = InterpolationMode::LINEAR;
		if (isKitRow && src.oscType == OscType::SAMPLE && src.ranges.getNumElements() == 1) {
			MultisampleRange* range = static_cast<MultisampleRange*>(src.ranges.getElement(0));
			range->sampleHolder.transpose = 0;
			range->sampleHolder.setCents(0);
		}
		sound->oscRetriggerPhase[s] = 0xFFFFFFFF;
	}

	sound->modulatorTranspose[0] = 0;
	sound->modulatorTranspose[1] = -12;
	sound->modulatorCents[0] = 0;
	sound->modulatorCents[1] = 0;
	sound->modulatorRetriggerPhase[0] = 0;
	sound->modulatorRetriggerPhase[1] = 0;
	sound->modulator1ToModulator0 = false;

	sound->transpose = 0;
	sound->setCents(0);
	sound->oscillatorSync = false;
	sound->numUnison = 1;
	sound->unisonDetune = 8;
	sound->unisonStereoSpread = 0;
	sound->synthMode = SynthMode::SUBTRACTIVE;
	sound->polyphonic = isKitRow ? PolyphonyMode::AUTO : PolyphonyMode::POLY;
	sound->voicePriority = VoicePriority::MEDIUM;
	sound->lpfMode = FilterMode::TRANSISTOR_24DB;
	sound->hpfMode = FilterMode::HPLADDER;
	sound->filterRoute = FilterRoute::HIGH_TO_LOW;
	sound->lfoGlobalWaveType = LFOType::TRIANGLE;
	sound->lfoLocalWaveType = LFOType::TRIANGLE;
	sound->lfoGlobalSyncType = SYNC_TYPE_EVEN;
	sound->lfoGlobalSyncLevel = SYNC_LEVEL_NONE;

	ParamCollectionSummary* unpatchedSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_ARP_GATE, 0);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_ARP_RATCHET_PROBABILITY,
	           NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_ARP_RATCHET_AMOUNT, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_ARP_SEQUENCE_LENGTH, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_ARP_RHYTHM, NEGATIVE_ONE_Q31);
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_PORTAMENTO, NEGATIVE_ONE_Q31);

	ParamCollectionSummary* patchedSummary = paramManager->getPatchedParamSetSummary();
	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_VOLUME, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_A_VOLUME, ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_B_VOLUME, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_NOISE_VOLUME, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_0_VOLUME, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_1_VOLUME, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_0_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_1_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_CARRIER_0_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_CARRIER_1_FEEDBACK, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_LPF_FREQ, ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_LPF_RESONANCE, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_LPF_MORPH, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_HPF_FREQ, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_HPF_RESONANCE, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_HPF_MORPH, NEGATIVE_ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_A_PHASE_WIDTH, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_B_PHASE_WIDTH, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_A_WAVE_INDEX, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_B_WAVE_INDEX, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_PITCH_ADJUST, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_A_PITCH_ADJUST, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_OSC_B_PITCH_ADJUST, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_0_PITCH_ADJUST, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_MODULATOR_1_PITCH_ADJUST, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_0_ATTACK,
	           getParamFromUserValue(params::LOCAL_ENV_0_ATTACK, 0));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_0_DECAY,
	           getParamFromUserValue(params::LOCAL_ENV_0_DECAY, 20));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_0_SUSTAIN, ONE_Q31);
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_0_RELEASE,
	           getParamFromUserValue(params::LOCAL_ENV_0_RELEASE, 0));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_1_ATTACK,
	           getParamFromUserValue(params::LOCAL_ENV_1_ATTACK, 20));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_1_DECAY,
	           getParamFromUserValue(params::LOCAL_ENV_1_DECAY, 20));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_1_SUSTAIN,
	           getParamFromUserValue(params::LOCAL_ENV_1_SUSTAIN, 25));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_ENV_1_RELEASE,
	           getParamFromUserValue(params::LOCAL_ENV_1_RELEASE, 20));
	resetParam(modelStack, patchedSummary, patchedParams, params::LOCAL_LFO_LOCAL_FREQ, 0);
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_LFO_FREQ,
	           getParamFromUserValue(params::GLOBAL_LFO_FREQ, 30));
	resetParam(modelStack, patchedSummary, patchedParams, params::GLOBAL_ARP_RATE, 0);

	// Reset modulation matrix to default velocity + expression cables while preserving sidechain ducking
	ParamCollectionSummary* cableSummary = paramManager->getPatchCableSetSummary();
	PatchCableSet* patchCableSet = paramManager->getPatchCableSet();
	ModelStackWithParamCollection* msCables = modelStack->addParamCollection(patchCableSet, cableSummary);
	bool hadSidechainCable = false;
	int32_t sidechainCableValue = 0;
	for (int32_t c = patchCableSet->numPatchCables - 1; c >= 0; c--) {
		PatchCable& cable = patchCableSet->patchCables[c];
		if (!hadSidechainCable && cable.from == PatchSource::SIDECHAIN
		    && cable.destinationParamDescriptor.isJustAParam()
		    && cable.destinationParamDescriptor.getJustTheParam() == params::GLOBAL_VOLUME_POST_REVERB_SEND) {
			hadSidechainCable = true;
			sidechainCableValue = cable.param.getCurrentValue();
		}
		patchCableSet->deletePatchCable(msCables, c);
	}
	patchCableSet->patchCables[patchCableSet->numPatchCables++].setup(
	    PatchSource::VELOCITY, params::LOCAL_VOLUME, getParamFromUserValue(params::PATCH_CABLE, 50));
	patchCableSet->patchCables[patchCableSet->numPatchCables++].setup(
	    PatchSource::AFTERTOUCH, params::LOCAL_VOLUME, getParamFromUserValue(params::PATCH_CABLE, 33));
	patchCableSet->patchCables[patchCableSet->numPatchCables++].setup(
	    PatchSource::Y, params::LOCAL_LPF_FREQ, getParamFromUserValue(params::PATCH_CABLE, 20));
	if (hadSidechainCable) {
		patchCableSet->patchCables[patchCableSet->numPatchCables++].setup(
		    PatchSource::SIDECHAIN, params::GLOBAL_VOLUME_POST_REVERB_SEND, sidechainCableValue);
	}
	patchCableSet->setupPatching(msCables);

	if (soundEditor.currentArpSettings) {
		*soundEditor.currentArpSettings = ArpeggiatorSettings{};
	}
	if (ArpeggiatorBase* arp = sound->getArp()) {
		arp->reset();
	}

	resetBendRanges(paramManager, getCurrentClip()->output);

	InstrumentClip* clip = getCurrentInstrumentClip();
	if (isKitRow) {
		if (NoteRow* noteRow = modelStack->getNoteRowAllowNull()) {
			noteRow->sequenceDirectionMode = SequenceDirection::FORWARD;
		}
	}
	else if (clip) {
		clip->sequenceDirectionMode = SequenceDirection::FORWARD;
	}

	sound->doneReadingFromFile();
	sound->patcher.performInitialPatching(sound, paramManager);
	soundEditor.markInstrumentAsEdited();
}

void resetAudioClipOther(AudioClip* audioClip, ParamManagerForTimeline* paramManager,
                         ModelStackWithThreeMainThings* modelStack) {
	ParamCollectionSummary* unpatchedSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	resetParam(modelStack, unpatchedSummary, unpatchedParams, params::UNPATCHED_PITCH_ADJUST, 0);

	bool wasReversed = audioClip->sampleControls.reversed;
	audioClip->attack = -2147483648;
	audioClip->voicePriority = VoicePriority::MEDIUM;
	audioClip->sampleControls.reversed = false;
	audioClip->sampleControls.pitchAndSpeedAreIndependent = true;
	audioClip->sampleControls.interpolationMode = InterpolationMode::LINEAR;

	if (wasReversed && audioClip->voiceSample) {
		audioClip->unassignVoiceSample(false);
	}
}

void resetMidiOrCvOther(InstrumentClip* clip, ParamManagerForTimeline* paramManager) {
	clip->arpSettings = ArpeggiatorSettings{};
	clip->arpeggiatorRate = 0;
	clip->arpeggiatorGate = 0;
	clip->arpeggiatorRatchetProbability = 0;
	clip->arpeggiatorRatchetAmount = 0;
	clip->arpeggiatorSequenceLength = 0;
	clip->arpeggiatorRhythm = 0;
	clip->sequenceDirectionMode = SequenceDirection::FORWARD;

	if (clip->output->type == OutputType::MIDI_OUT) {
		clip->midiBank = 128;
		clip->midiSub = 128;
		clip->midiPGM = 128;
	}

	if (paramManager) {
		resetBendRanges(paramManager, clip->output);
	}

	if (clip->output->type == OutputType::MIDI_OUT || clip->output->type == OutputType::CV) {
		static_cast<MelodicInstrument*>(clip->output)->arpeggiator.reset();
	}
}

} // namespace

bool ResetSettings::isRelevant(ModControllableAudio* modControllable, int32_t whichThing) {
	if (scope_ == ResetScope::MIX_AND_FX) {
		return (modControllable != nullptr);
	}
	return true;
}

void ResetSettings::beginSession(MenuItem* navigatedBackwardFrom) {
	if (display->have7SEG()) {
		display->setText(l10n::get(l10n::String::STRING_FOR_SURE), false, 255, true);
	}
}

void ResetSettings::drawPixelsForOled() {
	deluge::hid::display::OLED::drawStringCentred(
	    l10n::get(l10n::String::STRING_FOR_ARE_YOU_SURE_QMARK), 22 + OLED_MAIN_TOPMOST_PIXEL,
	    deluge::hid::display::OLED::oledMainImage[0], OLED_MAIN_WIDTH_PIXELS, kTextSpacingX, kTextSpacingY);
}

MenuItem* ResetSettings::selectButtonPress() {
	performReset();
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_RESET_DONE));
	return nullptr;
}

void ResetSettings::performReset() {
	Clip* clip = getCurrentClip();
	if (!clip) {
		return;
	}

	actionLogger.deleteAllLogs();

	if (scope_ == ResetScope::MIX_AND_FX) {
		if (!soundEditor.currentModControllable || !soundEditor.currentParamManager) {
			return;
		}
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);
		if (soundEditor.currentSound) {
			resetSoundMixAndFX(soundEditor.currentSound, soundEditor.currentParamManager, modelStack);
		}
		else {
			bool isAudioClip = (clip->type == ClipType::AUDIO);
			resetGlobalEffectableMixAndFX(static_cast<GlobalEffectableForClip*>(soundEditor.currentModControllable),
			                              soundEditor.currentParamManager, modelStack, isAudioClip);
		}
	}
	else {
		if (clip->type == ClipType::AUDIO && soundEditor.currentParamManager) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);
			resetAudioClipOther(static_cast<AudioClip*>(clip), soundEditor.currentParamManager, modelStack);
		}
		else if (soundEditor.currentSound && soundEditor.currentParamManager) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);
			resetSoundOther(soundEditor.currentSound, soundEditor.currentParamManager, modelStack);
		}
		else if (soundEditor.editingCVOrMIDIClip()) {
			resetMidiOrCvOther(static_cast<InstrumentClip*>(clip), soundEditor.currentParamManager);
		}
	}

	view.setModLedStates();
	if (getRootUI() == &automationView) {
		uiNeedsRendering(&automationView);
	}
	else if (getRootUI() == &instrumentClipView) {
		uiNeedsRendering(&instrumentClipView);
	}
}

} // namespace deluge::gui::menu_item::clip
