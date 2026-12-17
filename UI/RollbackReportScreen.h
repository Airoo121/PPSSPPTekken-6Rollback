#pragma once

#include "Common/UI/PopupScreens.h"
#include "Common/UI/View.h"
#include "Core/RollbackReport.h"

// "Report a Problem" on the main menu (below Check for Updates): makes a .zip of
// the latest rollback logs with private data removed so it can be saved to Downloads,
// shared directly, or attached to a GitHub issue. Nothing is uploaded by the app.
class RollbackReportScreen : public UI::PopupScreen {
public:
	RollbackReportScreen();
	const char *tag() const override { return "RollbackReport"; }

protected:
	bool ShowButtons() const override { return false; }
	UI::Size PopupWidth() const override { return 640; }
	void CreatePopupContents(UI::ViewGroup *parent) override;

private:
	enum class Action {
		SaveAndOpen,
		Share,
		OpenGitHub,
		Email,
	};

	void RunAction(Action action);
	void OpenIssuePage();

	RollbackReport::Result result_;
	bool created_ = false;
	bool savedToDownloads_ = false;
	bool shared_ = false;
};
