#pragma once

// Settings > Video Capture & Instant Replay.

#include "UI/SimpleDialogScreen.h"

class CaptureSettingsScreen : public UISimpleBaseDialogScreen {
public:
	CaptureSettingsScreen(const Path &gamePath) : UISimpleBaseDialogScreen(gamePath, SimpleDialogFlags::ContentsCanScroll) {}
	void CreateDialogViews(UI::ViewGroup *parent) override;
	std::string_view GetTitle() const override;
	const char *tag() const override { return "CaptureSettings"; }
	void onFinish(DialogResult result) override;

private:
	int replayIndex_ = 1;
	int resolutionIndex_ = 1;
	int fpsIndex_ = 0;
};
