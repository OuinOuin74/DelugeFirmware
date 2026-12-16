#include "selection.h"
#include "gui/menu_item/menu_item.h"
#include "gui/ui/sound_editor.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"

namespace deluge::gui::menu_item {
void Selection::drawValue() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	if (display->have7SEG()) {
		const auto options = this->getOptions();
		int32_t value = this->getValue();
		if (value >= 0 && value < (int32_t)options.size()) {
			display->setScrollingText(options[value].data());
		}
		else {
			display->setText("", false, false);
		}
	}
}

void Selection::drawPixelsForOled() {
	auto value = this->getValue();
	// Move scroll
	if (soundEditor.menuCurrentScroll > value) {
		soundEditor.menuCurrentScroll = value;
	}
	else if (soundEditor.menuCurrentScroll < value - kOLEDMenuNumOptionsVisible + 1) {
		soundEditor.menuCurrentScroll = value - kOLEDMenuNumOptionsVisible + 1;
	}

	const int32_t selectedOption = value - soundEditor.menuCurrentScroll;

	MenuItem::drawItemsForOled(std::span{getOptions().data(), getOptions().size()}, selectedOption,
	                           soundEditor.menuCurrentScroll);
}

// renders check box on OLED and dot on 7seg
void Selection::displayToggleValue() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		drawName();
	}
}

void Selection::renderSubmenuItemTypeForOled(int32_t yPixel) {
	int32_t startX = getSubmenuItemTypeRenderIconStart();
	uint8_t const* icon;
	if (isToggle()) {
		icon = getToggleValue() ? deluge::hid::display::OLED::checkedBoxIcon
		                        : deluge::hid::display::OLED::uncheckedBoxIcon;
	}
	else {
		icon = deluge::hid::display::OLED::submenuArrowIcon;
	}
	deluge::hid::display::OLED::drawGraphicMultiLine(icon, startX, yPixel, 7,
	                                                 deluge::hid::display::OLED::oledMainImage[0]);
}

} // namespace deluge::gui::menu_item
