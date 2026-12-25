#include "UI/RollbackReportScreen.h"

#include <functional>
#include <string>

#include "ppsspp_config.h"
#include "Common/Data/Text/I18n.h"
#include "Common/StringUtils.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/UI/Notice.h"

RollbackReportScreen::RollbackReportScreen() : UI::PopupScreen("Report a Problem") {}

void RollbackReportScreen::RunAction(Action action) {
	if (!created_ || !result_.ok) {
		result_ = RollbackReport::Create();
		created_ = true;
		savedToDownloads_ = false;
		shared_ = false;
	}
	if (result_.ok) {
#if PPSSPP_PLATFORM(ANDROID)
		const std::string zipPath = result_.zip.ToString();
		switch (action) {
		case Action::SaveAndOpen:
			if (!savedToDownloads_) {
				System_PublishReportFile(zipPath, "save_open");
				savedToDownloads_ = true;
			} else {
				System_PublishReportFile(zipPath, "open_downloads");
			}
			break;
		case Action::Share:
			System_PublishReportFile(zipPath, "share");
			shared_ = true;
			break;
		case Action::OpenGitHub:
			if (!savedToDownloads_) {
				// Finish saving directly to Download/ first, then open GitHub in browser.
				System_PublishReportFile(zipPath, "save_github|" + RollbackReport::IssueUrl(result_.fileName));
				savedToDownloads_ = true;
			} else {
				OpenIssuePage();
			}
			break;
		case Action::Email:
			System_PublishReportFile(zipPath, "email");
			shared_ = true;
			break;
		}
#else
		switch (action) {
		case Action::SaveAndOpen:
			System_ShowFileInFolder(result_.zip);
			savedToDownloads_ = true;
			break;
		case Action::Share:
			System_ShowFileInFolder(result_.zip);
			savedToDownloads_ = true;
			break;
		case Action::OpenGitHub:
			if (!savedToDownloads_) {
				System_ShowFileInFolder(result_.zip);
				savedToDownloads_ = true;
			}
			OpenIssuePage();
			break;
		case Action::Email:
			System_ShowFileInFolder(result_.zip);
			savedToDownloads_ = true;
			System_LaunchUrl(LaunchUrlType::EMAIL_ADDRESS, std::string("mailto:") + RollbackReport::REPORT_EMAIL +
				"?subject=RollbackPSPTekken%20problem%20report%20" + result_.fileName +
				"&body=What%20happened%3A%0A%0AWhen%20(time%2C%20round)%3A%0A%0AWi-Fi%2C%20mobile%20data%20or%20cable%3A%0A%0A"
				"Please%20attach%20the%20.zip%20from%20the%20folder%20that%20just%20opened.");
			break;
		}
#endif
	}
	RecreateViews();
}

void RollbackReportScreen::OpenIssuePage() {
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, RollbackReport::IssueUrl(result_.fileName));
}

void RollbackReportScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	auto di = GetI18NCategory(I18NCat::DIALOG);
#if PPSSPP_PLATFORM(ANDROID)
	const bool android = true;
#else
	const bool android = false;
#endif

	LinearLayout *content = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(14, 8, 14, 10))));
	content->SetSpacing(6.0f);

	auto makeRow = [&]() {
		LinearLayout *row = content->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		row->SetSpacing(8.0f);
		return row;
	};
	auto addButton = [](LinearLayout *row, std::string_view label, ImageID icon, std::function<void()> action) {
		Choice *btn = row->Add(new Choice(label, icon, new LinearLayoutParams(1.0f)));
		btn->OnClick.Add([action](EventParams &) { action(); });
		return btn;
	};
	auto addHint = [&](std::string_view text) {
		content->Add(new TextView(text, ALIGN_LEFT | ALIGN_VCENTER | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(4, 0, 4, 2))));
	};
	auto close = [this]() { TriggerFinish(DR_CANCEL); };

	if (!created_) {
		content->Add(new NoticeView(
			NoticeLevel::INFO,
			"Pack rollback match logs into a .zip",
			std::string("IPs, server names, MACs, nicknames and chat are removed automatically. Nothing is uploaded by the app.\n"
				"Send the .zip by email to ") + RollbackReport::REPORT_EMAIL + ", or attach it on GitHub (everyone can see it there).\n"
				"If you can, ask your opponent to send their report too.",
			new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

		if (android) {
			addHint("Saves directly to Download/ (top of Downloads & Recent), or share straight to Discord / Messenger.");
			LinearLayout *row1 = makeRow();
			addButton(row1, "Save to Downloads", ImageID("I_DOWNLOAD"), [this]() { RunAction(Action::SaveAndOpen); });
			addButton(row1, "Share report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Share); });
			LinearLayout *row2 = makeRow();
			addButton(row2, "Email report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Email); });
			addButton(row2, "Open GitHub", ImageID("I_INFO"), [this]() { RunAction(Action::OpenGitHub); });
			LinearLayout *row3 = makeRow();
			addButton(row3, di->T("Cancel"), ImageID("I_CROSS"), close);
		} else {
			addHint("Saves to memstick/PSP/SYSTEM/REPORTS and opens the folder so you can attach the .zip anywhere.");
			LinearLayout *row1 = makeRow();
			addButton(row1, "Save & Open Folder", ImageID("I_FOLDER_OPEN"), [this]() { RunAction(Action::SaveAndOpen); });
			addButton(row1, "Open GitHub", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::OpenGitHub); });
			LinearLayout *row2 = makeRow();
			addButton(row2, "Email report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Email); });
			addButton(row2, di->T("Cancel"), ImageID("I_CROSS"), close);
		}
		return;
	}

	if (!result_.ok) {
		content->Add(new NoticeView(
			NoticeLevel::ERROR,
			"The report could not be created.",
			result_.error,
			new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		LinearLayout *row = makeRow();
		addButton(row, "Try again", ImageID("I_RESTORE"), [this]() { created_ = false; savedToDownloads_ = false; shared_ = false; RecreateViews(); });
		addButton(row, di->T("Close"), ImageID("I_CROSS"), close);
		return;
	}

	const std::string fileDetails = StringFromFormat("%s (%d log files)", result_.fileName.c_str(), result_.logFiles);
	if (android) {
		if (savedToDownloads_) {
			content->Add(new NoticeView(
				NoticeLevel::SUCCESS,
				"Saved to Downloads",
				fileDetails + "\nFind it at the top of Downloads or Recent. Email it to " + std::string(RollbackReport::REPORT_EMAIL) + ".",
				new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		} else {
			content->Add(new NoticeView(
				NoticeLevel::SUCCESS,
				"Report ready to share",
				fileDetails + "\nSend directly to Discord, Messenger, Telegram, or save to Downloads below.",
				new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		}
	} else {
		content->Add(new NoticeView(
			NoticeLevel::SUCCESS,
			"Report saved",
			fileDetails + "\nSaved in memstick/PSP/SYSTEM/REPORTS. Email it to " + std::string(RollbackReport::REPORT_EMAIL) + ".",
			new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	}

	if (result_.logFiles == 0) {
		content->Add(new NoticeView(
			NoticeLevel::WARN,
			"No match logs found yet",
			"Play an online match first if the problem happens during a match.",
			new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	}

	if (android) {
		LinearLayout *row1 = makeRow();
		if (savedToDownloads_) {
			addButton(row1, "Open Downloads", ImageID("I_FOLDER_OPEN"), [this]() { RunAction(Action::SaveAndOpen); });
		} else {
			addButton(row1, "Save to Downloads", ImageID("I_DOWNLOAD"), [this]() { RunAction(Action::SaveAndOpen); });
		}
		addButton(row1, "Share report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Share); });
		LinearLayout *row2 = makeRow();
		addButton(row2, "Email report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Email); });
		addButton(row2, "Open GitHub", ImageID("I_INFO"), [this]() { RunAction(Action::OpenGitHub); });
		LinearLayout *row3 = makeRow();
		addButton(row3, di->T("Close"), ImageID("I_CROSS"), close);
	} else {
		LinearLayout *row = makeRow();
		addButton(row, "Open folder", ImageID("I_FOLDER_OPEN"), [this]() { RunAction(Action::SaveAndOpen); });
		addButton(row, "Open GitHub", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::OpenGitHub); });
		LinearLayout *row2 = makeRow();
		addButton(row2, "Email report", ImageID("I_LINK_OUT"), [this]() { RunAction(Action::Email); });
		addButton(row2, di->T("Close"), ImageID("I_CROSS"), close);
	}
}
