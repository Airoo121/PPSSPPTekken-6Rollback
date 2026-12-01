#include "UI/RollbackUpdateScreen.h"
#include "Core/RollbackBuildInfo.h"

#include <string>
#include <vector>

#include "Common/Data/Text/I18n.h"
#include "Common/Render/DrawBuffer.h"
#include "Common/StringUtils.h"
#include "Common/UI/Context.h"
#include "Common/UI/Notice.h"
#include "Common/UI/ScrollView.h"
#include "Core/System.h"

using RollbackUpdater::CheckState;
using RollbackUpdater::InstallState;

RollbackUpdateScreen::RollbackUpdateScreen() : UI::PopupScreen(T(I18NCat::SYSTEM, "Check for Updates")) {}

int RollbackUpdateScreen::ViewKey(const RollbackUpdater::Status &status) {
	return (int)status.check * 16 + (int)status.install;
}

void RollbackUpdateScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	auto di = GetI18NCategory(I18NCat::DIALOG);
	const RollbackUpdater::Status status = RollbackUpdater::GetStatus();
	shownKey_ = ViewKey(status);
	progressText_ = nullptr;

	LinearLayout *content = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(14, 8, 14, 4))));
	content->SetSpacing(4.0f);
	auto addText = [&](std::string_view text, bool small = false) {
		return content->Add(new TextView(text, ALIGN_LEFT | ALIGN_VCENTER | FLAG_WRAP_TEXT, small, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	};
	auto addNotice = [&](NoticeLevel level, std::string_view text) {
		content->Add(new NoticeView(level, text, "", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(0, 4))))->SetWrapText(true);
	};

	LinearLayout *buttons = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(8, 8)));
	auto addButton = [&](std::string_view label, std::function<void()> action, bool enabled = true) {
		Choice *choice = buttons->Add(new Choice(label, new LinearLayoutParams(1.0f, Margins(5, 0))));
		choice->OnClick.Add([action](EventParams &) { action(); });
		choice->SetEnabled(enabled);
		return choice;
	};
	auto close = [this]() { TriggerFinish(DR_CANCEL); };
	const std::string current = StringFromFormat("%s: %s", di->T_cstr("Current version"), status.installedVersion.c_str());
	const std::string latest = StringFromFormat("%s: %s", di->T_cstr("Latest version"), status.latestVersion.c_str());

	switch (status.install) {
	case InstallState::Downloading:
		addText(StringFromFormat("%s %s...", di->T_cstr("Downloading update"), status.latestVersion.c_str()));
		progressText_ = addText(StringFromFormat("%d%%", (int)(status.progress * 100.0f)), true);
		addButton(di->T("Cancel"), []() { RollbackUpdater::CancelInstall(); });
		parent->Add(buttons);
		return;
	case InstallState::Verifying:
		addText(di->T("Verifying the download..."));
		return;
	case InstallState::Launching:
		addText(di->T("RollbackPSPTekken will now close to install the update, then start again."));
		addText(di->T("Your saves, save states and settings are kept."), true);
		return;
	case InstallState::InstallerOpened:
		addText(di->T("The Android installer is open. Approve the update there to finish."));
		addText(di->T("Your saves, save states and settings are kept."), true);
		addButton(di->T("Close"), close);
		parent->Add(buttons);
		return;
	default:
		break;
	}

	switch (status.check) {
	case CheckState::Idle:
	case CheckState::Checking:
		addText(di->T("Checking for updates..."));
		addText(current, true);
		addButton(di->T("Cancel"), close);
		break;
	case CheckState::Failed:
		addText(di->T("Couldn't check for updates."));
		addText(status.checkError, true);
		addText(current, true);
		addButton(di->T("Retry"), []() { RollbackUpdater::StartManualCheck(); });
		addButton(di->T("Close"), close);
		break;
	case CheckState::UpToDate: {
		addText(di->T("You're up to date"));
		addText(current, true);
		// What this installed version brought (built in, so it is right even
		// before the release is published).
		addText(std::string(di->T("What's new in")) + " " + ROLLBACK_APP_VERSION, true);
		ScrollView *scroll = content->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, 200.0f)));
		LinearLayout *notes = scroll->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		std::vector<std::string_view> lines;
		SplitString(ROLLBACK_RELEASE_NOTES, '\n', lines);
		for (std::string_view line : lines) {
			notes->Add(new TextView(line.empty() ? std::string_view(" ") : line, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		}
		addButton(di->T("OK"), close);
		break;
	}
	case CheckState::Available: {
		addText(di->T("A new version of RollbackPSPTekken is available."));
		addText(current, true);
		addText(latest, true);
		addText(di->T("Release notes"), true);
		ScrollView *scroll = content->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, 200.0f)));
		LinearLayout *notes = scroll->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		std::vector<std::string_view> lines;
		SplitString(status.notes.empty() ? std::string_view("(No release notes.)") : std::string_view(status.notes), '\n', lines);
		for (std::string_view line : lines) {
			notes->Add(new TextView(line.empty() ? std::string_view(" ") : line, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		}
		bool canInstall = status.hasPackage;
		if (!status.hasPackage) {
			addNotice(NoticeLevel::WARN, di->T("This release has no download for this device yet."));
		} else if (PSP_IsInited()) {
			canInstall = false;
			addNotice(NoticeLevel::INFO, di->T("Close the game and return to the main menu to update."));
		}
		if (status.install == InstallState::Failed) addNotice(NoticeLevel::ERROR, status.installError);
		addButton(di->T("Update Now"), []() { RollbackUpdater::StartInstall(); }, canInstall);
		addButton(di->T("Cancel"), close);
		break;
	}
	}
	parent->Add(buttons);
}

void RollbackUpdateScreen::update() {
	UI::PopupScreen::update();
	RollbackUpdater::Poll();
	const RollbackUpdater::Status status = RollbackUpdater::GetStatus();
	if (ViewKey(status) != shownKey_) {
		RecreateViews();
	} else if (progressText_) {
		progressText_->SetText(StringFromFormat("%d%%", (int)(status.progress * 100.0f)));
	}
}

void RollbackUpdateChoice::Draw(UIContext &dc) {
	UI::Choice::Draw(dc);
	if (!RollbackUpdater::IndicatorVisible()) return;
	const float radius = 7.0f;
	dc.Flush();
	dc.BeginNoTex();
	// Beside the label, or in the corner of the portrait icon button.
	const float x = iconOnly_ ? bounds_.x2() - 10.0f : bounds_.x2() - 24.0f;
	const float y = iconOnly_ ? bounds_.y + 10.0f : bounds_.centerY();
	dc.Draw()->FillCircle(x, y, radius, 24, 0xFF2D2DE6);  // Red (ABGR).
	dc.Flush();
	dc.Begin();
}
