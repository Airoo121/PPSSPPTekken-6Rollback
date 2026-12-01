#pragma once

#include "Common/UI/PopupScreens.h"
#include "Common/UI/View.h"
#include "Core/RollbackUpdater.h"

// The dialog opened by "Check for Updates" on the main menu (below Settings).
// It is never opened automatically.
class RollbackUpdateScreen : public UI::PopupScreen {
public:
	RollbackUpdateScreen();
	const char *tag() const override { return "RollbackUpdate"; }

protected:
	bool ShowButtons() const override { return false; }
	UI::Size PopupWidth() const override { return 620; }
	void CreatePopupContents(UI::ViewGroup *parent) override;
	void update() override;

private:
	static int ViewKey(const RollbackUpdater::Status &status);
	int shownKey_ = -1;
	UI::TextView *progressText_ = nullptr;
};

// "Check for Updates" with a small red dot when a newer release is known.
class RollbackUpdateChoice : public UI::Choice {
public:
	RollbackUpdateChoice(std::string_view text, UI::LayoutParams *layoutParams = nullptr) : UI::Choice(text, layoutParams) {}
	// Icon only, for the portrait main menu row.
	RollbackUpdateChoice(ImageID image, UI::LayoutParams *layoutParams = nullptr) : UI::Choice(image, layoutParams), iconOnly_(true) {}
	void Draw(UIContext &dc) override;

private:
	bool iconOnly_ = false;
};
