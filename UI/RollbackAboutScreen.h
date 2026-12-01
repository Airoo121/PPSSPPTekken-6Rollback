#pragma once

#include "UI/SimpleDialogScreen.h"

// "About Tekken 6 Rollback PPSSPP" on the main menu (below Check for Updates).
// Full screen like About PPSSPP: title with a back arrow, the text rolling up
// in the middle, link buttons in the side columns.
class RollbackAboutScreen : public UISimpleBaseDialogScreen {
public:
	RollbackAboutScreen() : UISimpleBaseDialogScreen(Path(), SimpleDialogFlags::Default) {}
	void update() override;

protected:
	ViewLayoutMode LayoutMode() const override { return ViewLayoutMode::ApplyInsets; }
	std::string_view GetTitle() const override { return "About Tekken 6 Rollback PPSSPP"; }
	void CreateDialogViews(UI::ViewGroup *parent) override;
	const char *tag() const override { return "RollbackAbout"; }
};
