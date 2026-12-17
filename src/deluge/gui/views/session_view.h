/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "gui/views/clip_navigation_timeline_view.h"
#include "hid/button.h"
#include "storage/flash_storage.h"

class AudioClip;
class Editor;
class InstrumentClip;
class Clip;
class ModelStack;
class StringBuf;

enum SessionGridMode : uint8_t {
	SessionGridModeEdit,
	SessionGridModeLaunch,
	SessionGridModeMaxElement // Keep as boundary
};

extern float getTransitionProgress();

constexpr uint32_t kGridHeight = kDisplayHeight;

// Clip Group colours
extern const uint8_t numDefaultClipGroupColours;
extern const uint8_t defaultClipGroupColours[];

class SessionView final : public ClipNavigationTimelineView {
public:
	SessionView();
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows);
	bool opened();
	void focusRegained();

	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine);
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity);
	ActionResult horizontalEncoderAction(int32_t offset);
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine);
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);
	void removeClip(Clip* clip);
	void redrawClipsOnScreen(bool doRender = true);
	uint32_t getMaxZoom();
	void cloneClip(uint8_t yDisplayFrom, uint8_t yDisplayTo);
	bool renderRow(ModelStack* modelStack, uint8_t yDisplay, RGB thisImage[kDisplayWidth + kSideBarWidth],
	               uint8_t thisOccupancyMask[kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true);
	void graphicsRoutine();
	void requestRendering(UI* ui, uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);

	int32_t getClipPlaceOnScreen(Clip* clip);
	void drawStatusSquare(uint8_t yDisplay, RGB thisImage[]);
	void drawSectionSquare(uint8_t yDisplay, RGB thisImage[]);
	bool calculateZoomPinSquares(uint32_t oldScroll, uint32_t newScroll, uint32_t newZoom, uint32_t oldZoom);
	uint32_t getMaxLength();
	bool setupScroll(uint32_t oldScroll);
	uint32_t getClipLocalScroll(Clip* loopable, uint32_t overviewScroll, uint32_t xZoom);
	void flashPlayRoutine();

	void modEncoderButtonAction(uint8_t whichModEncoder, bool on);
	void modButtonAction(uint8_t whichButton, bool on);
	void selectEncoderAction(int8_t offset);
	ActionResult timerCallback();
	void noteRowChanged(InstrumentClip* clip, NoteRow* noteRow);
	void setLedStates();
	void editNumRepeatsTilLaunch(int32_t offset);
	uint32_t getGreyedOutRowsNotRepresentingOutput(Output* output);
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true);
	void midiLearnFlash();

	void transitionToViewForClip(Clip* clip = NULL);
	void transitionToSessionView();
	void finishedTransitioningHere();
	void playbackEnded();
	void clipNeedsReRendering(Clip* clip);
	void sampleNeedsReRendering(Sample* sample);
	Clip* getClipOnScreen(int32_t yDisplay);
	void modEncoderAction(int32_t whichModEncoder, int32_t offset);
	ActionResult verticalScrollOneSquare(int32_t direction);

	void renderOLED(uint8_t image[][OLED_MAIN_WIDTH_PIXELS]);
	void displayTempoBPM(StringBuf& tempoBPM, bool clearArea);
	void displayCurrentRootNoteAndScaleName(StringBuf& rootNoteAndScaleName, bool clearArea);
	void displayPotentialTempoChange(UI* ui);

	float lastDisplayedTempo = 0.0f;

	// 7SEG only
	void redrawNumericDisplay();

	uint32_t selectedClipTimePressed;
	uint8_t selectedClipYDisplay;      // Where the clip is on screen
	uint8_t selectedClipPressYDisplay; // Where the user's finger actually is on screen
	uint8_t selectedClipPressXDisplay;
	bool clipWasSelectedWithShift; // Whether shift was held when clip pad started to be held
	bool performActionOnPadRelease;
	bool performActionOnSectionPadRelease; // Keep this separate from the above one because we don't want a mod encoder
	                                       // action to set this to false
	uint8_t sectionPressed;
	uint8_t masterCompEditMode;

	Clip* getClipForLayout();
	/// The held clip, except a green-mode press that is still a tap (a tap only mutes, it doesn't select)
	Clip* getClipForSelection();
	/// The held pad is being used for something else, so it won't mute on release and is selected now
	void markClipPressAsHold();

	void copyClipName(Clip* source, Clip* target, Output* targetOutput);

	// Members for grid layout
	inline bool gridFirstPadActive() { return (gridFirstPressedX != -1 && gridFirstPressedY != -1); }
	ActionResult gridHandlePads(int32_t x, int32_t y, int32_t on);
	void gridFinishNewTrackClipCreation(int32_t x, int32_t y, uint32_t targetSection, OutputType outputType,
	                                    bool padAlreadyReleased);
	void gridCancelNewTrackClipCreation();
	OutputType lastTypeCreated{OutputType::NONE};

	// ui
	UIType getUIType() { return UIType::SESSION_VIEW; }

private:
	void renderViewDisplay(char const* viewString = nullptr);
	void sectionPadAction(uint8_t y, bool on);
	void clipPressEnded();
	void drawSectionRepeatNumber();
	void beginEditingSectionRepeatsNum();
	Clip* createNewInstrumentClip(int32_t yDisplay);
	void goToArrangementEditor();
	void replaceInstrumentClipWithAudioClip(Clip* clip);
	void rowNeedsRenderingDependingOnSubMode(int32_t yDisplay);
	void setCentralLEDStates();

	// Members regarding rendering different layouts
private:
	void selectLayout(int8_t offset);

	bool sessionButtonActive = false;
	bool sessionButtonUsed = false;
	bool horizontalEncoderPressed = false;
	bool viewingRecordArmingActive = false;
	// Members for grid layout
private:
	bool gridRenderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                       uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);
	void gridRenderActionModes(int32_t y, RGB image[][kDisplayWidth + kSideBarWidth],
	                           uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);
	bool gridRenderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true);

	RGB gridRenderClipColor(Clip* clip);

	ActionResult gridHandlePadsEdit(int32_t x, int32_t y, int32_t on, Clip* clip);
	ActionResult gridHandlePadsLaunch(int32_t x, int32_t y, int32_t on, Clip* clip);
	ActionResult gridHandlePadsLaunchImmediate(int32_t x, int32_t y, int32_t on, Clip* clip);
	ActionResult gridHandlePadsLaunchWithSelection(int32_t x, int32_t y, int32_t on, Clip* clip);
	void gridHandlePadsLaunchToggleArming(Clip* clip, bool immediate);

	ActionResult gridHandleScroll(int32_t offsetX, int32_t offsetY);
	ActionResult gridMoveHeldTrack(int32_t offset);

	void gridTransitionToSessionView();
	void gridTransitionToViewForClip(Clip* clip);

	int32_t sectionMoveStart_ = -1;
	SessionGridMode gridModeSelected = SessionGridModeEdit;
	SessionGridMode gridModeActive = SessionGridModeEdit;
	bool gridActiveModeUsed = false;

	int32_t gridFirstPressedX = -1;
	int32_t gridFirstPressedY = -1;
	int32_t gridSecondPressedX = -1;
	int32_t gridSecondPressedY = -1;
	// Green mode with "Select in green mode": the pressed clip isn't selected until the press becomes a hold
	bool gridClipSelectionPending = false;

	inline bool gridSecondPadInactive() { return (gridSecondPressedX == -1 && gridSecondPressedY == -1); }

	inline void gridResetPresses(bool first = true, bool second = true) {
		if (first) {
			gridFirstPressedX = -1;
			gridFirstPressedY = -1;
			gridClipSelectionPending = false;
		}
		if (second) {
			gridSecondPressedX = -1;
			gridSecondPressedY = -1;
		}
	}

	bool gridPressIsStillTap();
	/// Green mode: selects the pressed clip once the press is past the hold time or used for something else
	void gridSelectPressedClipIfHeld();

	Clip* gridCloneClip(Clip* sourceClip);
	Clip* gridCreateClipInTrack(Output* targetOutput);
	bool gridCreateNewTrackForAudioClip(AudioClip* clip);
	bool gridCreateNewTrackForClip(OutputType type, InstrumentClip* clip, bool copyDrumsFromClip);
	AudioClip* gridCreateAudioClipWithNewTrack();
	InstrumentClip* gridCreateClipWithNewTrack(OutputType type);
	Clip* gridCreateClip(uint32_t targetSection, Output* targetOutput = nullptr, Clip* sourceClip = nullptr,
	                     OutputType newTrackType = OutputType::SYNTH);
	void gridClonePad(uint32_t sourceX, uint32_t sourceY, uint32_t targetX, uint32_t targetY);

	void gridStartSection(uint32_t section, bool instant);
	ActionResult gridMoveSection(int32_t offset);
	void gridFinishSectionMove(bool confirm);
	void gridToggleClipPlay(Clip* clip, bool instant);

	[[nodiscard]] static int32_t gridTrackCount();
	static uint32_t gridClipCountForTrack(Output* track);
	static int32_t gridTrackIndexFromTrack(Output* track, int32_t maxTrack);
	static Output* gridTrackFromIndex(int32_t trackIndex, int32_t maxTrack);
	static int32_t gridYFromSection(int32_t section);
	static int32_t gridSectionFromY(int32_t y);
	static int32_t gridXFromTrack(int32_t trackIndex);
	static int32_t gridTrackIndexFromX(int32_t x, int32_t maxTrack);
	static Output* gridTrackFromX(int32_t x, int32_t maxTrack);
	static Clip* gridClipFromCoords(int32_t x, int32_t y);

	inline void gridSetDefaultMode() {
		switch (FlashStorage::defaultGridActiveMode) {
		case GridDefaultActiveModeGreen: {
			gridModeSelected = SessionGridModeLaunch;
			break;
		}
		case GridDefaultActiveModeBlue: {
			gridModeSelected = SessionGridModeEdit;
			break;
		}
		}
	}
};

extern SessionView sessionView;
