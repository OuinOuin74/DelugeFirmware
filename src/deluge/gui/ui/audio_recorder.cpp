/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "gui/ui/audio_recorder.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/source.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include <algorithm>
#include <string.h>

AudioRecorder audioRecorder{};

extern "C" void routineForSD(void);

extern "C" {

#include "RZA1/spibsc/r_spibsc_flash_api.h"

void oledRoutine();
}

// We keep a separate FIL object here so we can be recording to a file at the same time as another file is open for
// reading. It no longer needs to be in this struct
struct RecorderFileSystemStuff recorderFileSystemStuff;

AudioRecorder::AudioRecorder() {
	recordingSource = AudioInputChannel::NONE;
	recorder = NULL;
}

bool AudioRecorder::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	*cols = 0xFFFFFFFF;
	return true;
}

bool AudioRecorder::opened() {
	updatedRecordingStatus = false;

	actionLogger.deleteAllLogs();

	// If we're already recording (probably the output) then no!
	if (recordingSource > AudioInputChannel::NONE) {
		return false;
	}

	// If recording for a Drum, set the name of the Drum
	if (getCurrentOutputType() == OutputType::KIT) {
		Kit* kit = getCurrentKit();
		SoundDrum* drum = (SoundDrum*)soundEditor.currentSound;
		String newName;

		Error error = newName.set("REC");
		if (error != Error::NONE) {
gotError:
			display->displayError(error);
			return false;
		}

		error = kit->makeDrumNameUnique(&newName, 1);
		if (error != Error::NONE) {
			goto gotError;
		}

		drum->name.set(&newName);
	}

	PadLEDs::clearTickSquares(true);

	bool inStereo = (AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn);
	int32_t newNumChannels = inStereo ? 2 : 1;
	bool success = setupRecordingToFile(inStereo ? AudioInputChannel::STEREO : AudioInputChannel::LEFT, newNumChannels,
	                                    AudioRecordingFolder::RECORD);
	if (success) {
		updatedRecordingStatus = !recorder->thresholdRecording;
		recorder->monitorInputLevels = display->haveOLED() && isThresholdRecording();
		soundEditor.setupShortcutBlink(soundEditor.currentSourceIndex, 4, 0);
		soundEditor.blinkShortcut();

		indicator_leds::setLedState(IndicatorLED::SYNTH, !soundEditor.editingKit());
		indicator_leds::setLedState(IndicatorLED::KIT, soundEditor.editingKit());
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
		indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
		indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
		indicator_leds::blinkLed(IndicatorLED::BACK);
		indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
		if (display->have7SEG()) {
			display->setNextTransitionDirection(0);
			display->setText(updatedRecordingStatus ? "REC" : "WAIT", false, 255, true);
		}
	}

	if (currentUIMode == UI_MODE_AUDITIONING) {
		instrumentClipView.cancelAllAuditioning();
	}

	return success;
}

namespace {
// x coordinate where level meter starts
constexpr int32_t kMeterStartX = 12;
// x coordinate where level meter ends
constexpr int32_t kMeterEndX = OLED_MAIN_WIDTH_PIXELS - 14;
// x coordinate of the dotted caution line; levels past it trigger the warning indicator (!)
constexpr int32_t kWarningStartX = 92;
// approxRMSLevel is the natural log of the mean absolute q31 sample value, so ln(2^31) is full scale
constexpr float kFullScaleLevel = 21.48756f;
// start of the caution zone, roughly 19dB below full scale
constexpr float kCautionLevel = kFullScaleLevel - 8.8f / 4.0f;

int32_t levelPosition(float level) {
	if (level < kCautionLevel) {
		return kMeterStartX
		       + static_cast<int32_t>(std::clamp((level - 8.0f) / (kCautionLevel - 8.0f), 0.0f, 1.0f)
		                              * (kWarningStartX - kMeterStartX));
	}
	return kWarningStartX
	       + static_cast<int32_t>(std::clamp((level - kCautionLevel) / (kFullScaleLevel - kCautionLevel), 0.0f, 1.0f)
	                              * (kMeterEndX - kWarningStartX));
}

inline void drawMeterPixel(uint8_t image[][OLED_MAIN_WIDTH_PIXELS], int32_t x, int32_t y) {
	if (x >= 0 && x < OLED_MAIN_WIDTH_PIXELS && y >= 0 && y < OLED_MAIN_HEIGHT_PIXELS) {
		image[y >> 3][x] |= (1u << (y & 7));
	}
}
} // namespace

AudioRecorder::ThresholdMeterState AudioRecorder::getThresholdMeterState() {
	const uint32_t animationTime = static_cast<uint64_t>(AudioEngine::audioSampleTimer) * 1000 / kSampleRate;

	// get current approximate RMS levels for the input source
	// when recording mono, show the left channel on both meters
	const auto level = recorder->getInputLevels();
	const float right = recorder->recordingNumChannels == 2 ? level.r : level.l;

	ThresholdMeterState state;
	state.levelEndX = {levelPosition(level.l), levelPosition(right)};
	state.recording = updatedRecordingStatus;
	if (state.recording) {
		state.blinkOn = (animationTime / 480) % 2 == 0;
	}
	else {
		const uint32_t thresholdBlinkPhase = animationTime % 750;
		state.blinkOn = thresholdBlinkPhase < 290 || thresholdBlinkPhase >= 570;
	}
	return state;
}

bool AudioRecorder::isThresholdRecording() {
	// thresholdRecording clears as soon as the input triggers recording. Keep the
	// meter visible for the whole take using the configured threshold instead.
	return recorder && recorder->startValueThreshold > 0;
}

void AudioRecorder::graphicsRoutine() {
	// while threshold recording on OLED, redraw only when the meter level or blink state has changed
	if (display->haveOLED() && isThresholdRecording() && recorder->status == RECORDER_STATUS_CAPTURING_DATA
	    && getThresholdMeterState() != lastRenderedThresholdMeterState) {
		renderUIsForOled();
	}
}

void AudioRecorder::renderOLED(uint8_t image[][OLED_MAIN_WIDTH_PIXELS]) {
	// if not threshold recording, display the standard UI without the level meter
	if (!isThresholdRecording()) {
		char const* currentStatusText = updatedRecordingStatus ? "Recording" : "Waiting";
		deluge::hid::display::OLED::drawStringCentred(currentStatusText, 19, image[0], OLED_MAIN_WIDTH_PIXELS,
		                                              kTextBigSpacingX, kTextBigSizeY);
		return;
	}

	// y coordinate of the "WAITING..." / "RECORDING" text; the rest of the layout is positioned relative to it
	constexpr int32_t topY = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_VISIBLE_HEIGHT - 40) / 2 + 2;

	// draw from a snapshot of the state and remember it, so graphicsRoutine() can tell when it changes
	const ThresholdMeterState state = getThresholdMeterState();
	lastRenderedThresholdMeterState = state;

	// draw the recording status; while recording, also blink a record dot to the left of the text
	if (state.recording) {
		deluge::hid::display::OLED::drawString("RECORDING", 12, topY, image[0], OLED_MAIN_WIDTH_PIXELS,
		                                       kTextBigSpacingX, kTextBigSizeY);
		if (state.blinkOn) {
			for (int32_t row = 0; row < 5; ++row) {
				const int32_t inset = (row == 0 || row == 4) ? 1 : 0;
				deluge::hid::display::OLED::drawHorizontalLine(topY + 4 + row, 5 + inset, 9 - inset, image);
			}
		}
	}
	else {
		deluge::hid::display::OLED::drawStringCentred("WAITING...", topY, image[0], OLED_MAIN_WIDTH_PIXELS,
		                                              kTextBigSpacingX, kTextBigSizeY);
	}

	// draw left and right channel labels (L and R)
	deluge::hid::display::OLED::drawString("L", 6, topY + 18, image[0], OLED_MAIN_WIDTH_PIXELS, kTextSpacingX,
	                                       kTextSizeYUpdated);
	deluge::hid::display::OLED::drawString("R", 6, topY + 28, image[0], OLED_MAIN_WIDTH_PIXELS, kTextSpacingX,
	                                       kTextSizeYUpdated);

	// draw dotted caution line
	for (int32_t row = topY + 18; row <= topY + 34; row += 2) {
		drawMeterPixel(image, kWarningStartX, row);
	}

	// while waiting, blink a dotted line at the threshold level
	if (!state.recording && state.blinkOn) {
		int32_t thresholdPosition = levelPosition(recorder->startValueThreshold);
		for (int32_t row = topY + 18; row <= topY + 34; row += 2) {
			drawMeterPixel(image, thresholdPosition, row);
		}
	}

	// if either channel is past the caution line, display the warning indicator (!)
	if (std::max(state.levelEndX[0], state.levelEndX[1]) > kWarningStartX) {
		deluge::hid::display::OLED::drawChar('!', 119, topY + 20, image[0], OLED_MAIN_WIDTH_PIXELS, 3, kTextBigSizeY);
		// fill the gap at the bottom of the "!" stem's right column, which the 13px glyph leaves empty
		drawMeterPixel(image, 121, topY + 28);
	}

	// render input level meters for each channel: solid up to the caution line while recording,
	// otherwise checkered
	for (int32_t channel = 0; channel < 2; ++channel) {
		int32_t end = state.levelEndX[channel];
		for (int32_t column = kMeterStartX + 1; column <= end; ++column) {
			for (int32_t row = 0; row < 5; ++row) {
				if ((state.recording && column < kWarningStartX) || (column + row) % 2 == (state.recording ? 0 : 1)) {
					drawMeterPixel(image, column, topY + 19 + channel * 10 + row);
				}
			}
		}
	}
}

bool AudioRecorder::setupRecordingToFile(AudioInputChannel newMode, int32_t newNumChannels,
                                         AudioRecordingFolder folderID) {

	if (ALPHA_OR_BETA_VERSION && recordingSource > AudioInputChannel::NONE) {
		FREEZE_WITH_ERROR("E242");
	}

	recorder = AudioEngine::getNewRecorder(newNumChannels, folderID, newMode, false, false, kInternalButtonPressLatency,
	                                       {.neverUseThreshold = false});
	if (!recorder) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	recorder->allowFileAlterationAfter = true;

	recordingSource = newMode; // This sets recording to begin happening even as the file is created, below

	return true;
}

bool AudioRecorder::beginOutputRecording() {
	bool success = setupRecordingToFile(AudioInputChannel::OUTPUT, 2, AudioRecordingFolder::RESAMPLE);

	if (success) {
		indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
	}

	AudioEngine::bypassCulling =
	    true; // Not 100% sure if this will help. Leo was getting culled voices right on beginning resampling
	          // via an audition pad. But I'd more expect it to happen after the first render-window, which this
	          // won't help. Anyway, I suppose this can't do any harm here.

	return success;
}

void AudioRecorder::endRecordingSoon(int32_t buttonLatency) {

	// Make sure we don't call the same thing multiple times - I think there's a few scenarios where this could happen
	if (recorder && recorder->status == RECORDER_STATUS_CAPTURING_DATA) {
		display->displayLoadingAnimationText("Working");
		recorder->endSyncedRecording(buttonLatency);
	}
}

void AudioRecorder::slowRoutine() {
	if (recordingSource == AudioInputChannel::OUTPUT) {
		if (recorder->status >= RECORDER_STATUS_COMPLETE) {
			indicator_leds::setLedState(IndicatorLED::RECORD, (playbackHandler.recording == RecordingMode::NORMAL));
			finishRecording();
		}
	}
}

void AudioRecorder::process() {
	while (true) {

		AudioEngine::routineWithClusterLoading();

		uiTimerManager.routine();

		if (getCurrentUI() == this) {
			graphicsRoutine();
		}

		if (display->haveOLED()) {
			oledRoutine();
		}
		PIC::flush();

		readButtonsAndPads();

		AudioEngine::slowRoutine();

		// If recording has finished...
		if (recorder->status >= RECORDER_STATUS_COMPLETE || recorder->hadCardError) {

			if (recorder->status == RECORDER_STATUS_ABORTED || recorder->hadCardError) {
				if (recorder->hadCardError && recorder->status != RECORDER_STATUS_ABORTED) {
					recorder->abort();
					recorder->cardRoutine();
				}
			}

			else {
				// We want to attach that Sample to a Source right away...
				soundEditor.currentSound->unassignAllVoices();
				soundEditor.currentSource->setOscType(OscType::SAMPLE);
				soundEditor.currentMultiRange->getAudioFileHolder()->filePath.set(&recorder->sample->filePath);
				soundEditor.currentMultiRange->getAudioFileHolder()->setAudioFile(
				    recorder->sample, soundEditor.currentSource->sampleControls.reversed, true);
			}
			finishRecording();

			close();
			return;
		}

		// Or if recording's ongoing...
		else {
			if (recorder->recordingClippedRecently) {
				recorder->recordingClippedRecently = false;

				if (!display->hasPopup()) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIPPING_OCCURRED));
				}
			}
			// Checked independently of clipping so sustained clipping cannot hold off the Waiting -> Recording transition
			if (!updatedRecordingStatus && !recorder->thresholdRecording
			    && (recorder->numSamplesCaptured > recorder->minThresholdMargin)) {
				updatedRecordingStatus = true;
				if (getCurrentUI() == this) {
					if (display->have7SEG()) {
						display->setText("REC", false, 255, true);
					}
					else {
						renderUIsForOled();
					}
				}
			}
		}
	}
}

// Returns error code
void AudioRecorder::finishRecording() {
	recorder->pointerHeldElsewhere = false;

	AudioEngine::discardRecorder(recorder);

	recorder = NULL;
	recordingSource = AudioInputChannel::NONE;
	display->removeLoadingAnimation();
}

ActionResult AudioRecorder::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (!on) {
		return ActionResult::NOT_DEALT_WITH;
	}

	// We don't actually wrap up recording here, because this could be in fact called from the SD writing routines as
	// they wait - that'd be a tangle.
	if ((b == BACK) || (b == SELECT_ENC) || (b == RECORD)) {

		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		endRecordingSoon(kInternalButtonPressLatency);
	}
	else {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

bool AudioRecorder::isCurrentlyResampling() {
	return (recordingSource >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION && recorder
	        && recorder->status == RECORDER_STATUS_CAPTURING_DATA);
}

void AudioRecorder::changeThresholdRecordingMode(int8_t offset) {
	if (display->hasPopupOfType(DisplayPopupType::THRESHOLD_RECORDING_MODE)) {
		int8_t currentMode = util::to_underlying(FlashStorage::defaultThresholdRecordingMode);
		int8_t newMode = currentMode;
		if (offset < 0) {
			newMode = std::clamp(int8_t(currentMode + offset), kFirstThresholdRecordingMode, currentMode);
		}
		else if (offset > 0) {
			newMode = std::clamp(int8_t(currentMode + offset), currentMode, kLastThresholdRecordingMode);
		}

		if (newMode != currentMode) {
			FlashStorage::defaultThresholdRecordingMode = static_cast<ThresholdRecordingMode>(newMode);
			thresholdRecordingModeChanged = true;
		}
	}

	displayThresholdRecordingMode();
}

void AudioRecorder::displayThresholdRecordingMode() {
	DEF_STACK_STRING_BUF(popupMsg, 40);
	if (display->haveOLED()) {
		popupMsg.append("Threshold: ");
	}

	switch (FlashStorage::defaultThresholdRecordingMode) {
	case ThresholdRecordingMode::OFF:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DISABLED));
		break;

	case ThresholdRecordingMode::LOW:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_LOW));
		break;

	case ThresholdRecordingMode::MEDIUM:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MEDIUM));
		break;

	case ThresholdRecordingMode::HIGH:
		popupMsg.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HIGH));
		break;

	default:
		break;
	}

	display->popupText(popupMsg.c_str(), DisplayPopupType::THRESHOLD_RECORDING_MODE);
}

void AudioRecorder::saveThresholdRecordingModeIfChanged() {
	if (thresholdRecordingModeChanged && !AudioEngine::audioRoutineLocked) {
		thresholdRecordingModeChanged = false;
		FlashStorage::writeSettings();
	}
}
