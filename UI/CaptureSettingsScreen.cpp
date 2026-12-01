// Settings > Video Capture & Instant Replay.

#include "ppsspp_config.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Common/Data/Text/I18n.h"
#include "Common/System/Request.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/View.h"
#include "Core/Capture/Capture.h"
#include "Core/Config.h"
#include "Core/KeyMap.h"
#include "UI/CaptureSettingsScreen.h"
#include "UI/ControlMappingScreen.h"
#include "UI/TouchControlLayoutScreen.h"

namespace {

const int kReplaySeconds[] = { 15, 30, 60, 120 };
const int kResolutions[] = { 480, 720, 1080 };
const int kFps[] = { 30, 60 };

template <size_t N>
int IndexOf(const int (&values)[N], int value, int fallback) {
	for (size_t i = 0; i < N; ++i) {
		if (values[i] == value)
			return (int)i;
	}
	return fallback;
}

// Current shortcut(s) for an action, plus any other action using the same input.
std::string DescribeShortcut(int vkey, std::string *conflict) {
	std::vector<KeyMap::MultiInputMapping> mappings;
	KeyMap::InputMappingsFromPspButton(vkey, &mappings, true);
	if (mappings.empty())
		return "(none)";
	std::string text;
	for (const auto &m : mappings) {
		if (!text.empty())
			text += ", ";
		text += m.ToVisualString();
		// Another action bound to exactly the same input (or a single key of a combo).
		for (const auto &single : m.mappings) {
			std::vector<int> users;
			KeyMap::InputMappingToPspButton(single, &users);
			for (int user : users) {
				if (user == vkey)
					continue;
				std::vector<KeyMap::MultiInputMapping> other;
				KeyMap::InputMappingsFromPspButton(user, &other, true);
				for (const auto &o : other) {
					if (o == m || (m.mappings.size() == 1 && o.EqualsSingleMapping(single))) {
						*conflict = KeyMap::GetPspButtonName(user);
					}
				}
			}
		}
	}
	return text;
}

}  // namespace

std::string_view CaptureSettingsScreen::GetTitle() const {
	auto sy = GetI18NCategory(I18NCat::SYSTEM);
	return sy->T("Video Capture & Instant Replay");
}

void CaptureSettingsScreen::onFinish(DialogResult result) {
	g_Config.Save("CaptureSettingsScreen::onFinish");
}

void CaptureSettingsScreen::CreateDialogViews(UI::ViewGroup *parent) {
	using namespace UI;
	auto sy = GetI18NCategory(I18NCat::SYSTEM);
	auto co = GetI18NCategory(I18NCat::CONTROLS);
	auto di = GetI18NCategory(I18NCat::DIALOG);

	const Capture::Status status = Capture::GetStatus();
	if (!status.supported && !status.unsupportedReason.empty()) {
		parent->Add(new TextView(std::string(sy->T("Recording not supported")) + ": " + status.unsupportedReason, ALIGN_LEFT | FLAG_WRAP_TEXT,
			false, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 8))));
	} else if (!status.encoderName.empty()) {
		parent->Add(new TextView(std::string(sy->T("Encoder")) + ": " + status.encoderName + (status.hardware ? " (hardware)" : " (software)"),
			ALIGN_LEFT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 8))));
	}

	// --- Instant Replay ---
	parent->Add(new ItemHeader(sy->T("Instant Replay")));
	parent->Add(new CheckBox(&g_Config.bCaptureInstantReplay, sy->T("Enable Instant Replay")));
	static const char *replayChoices[] = { "15 seconds", "30 seconds", "60 seconds", "120 seconds" };
	replayIndex_ = IndexOf(kReplaySeconds, g_Config.iCaptureReplaySeconds, 1);
	PopupMultiChoice *replay = parent->Add(new PopupMultiChoice(&replayIndex_, sy->T("Replay Duration"), replayChoices, 0, ARRAY_SIZE(replayChoices), I18NCat::SYSTEM, screenManager()));
	replay->OnChoice.Add([this](EventParams &) {
		g_Config.iCaptureReplaySeconds = kReplaySeconds[std::clamp(replayIndex_, 0, 3)];
	});
	replay->SetEnabledPtr(&g_Config.bCaptureInstantReplay);
	CheckBox *replayButton = parent->Add(new CheckBox(&g_Config.bCaptureShowReplayButton, sy->T("Show Replay Button")));
	replayButton->SetEnabledPtr(&g_Config.bCaptureInstantReplay);
	CheckBox *replayNotice = parent->Add(new CheckBox(&g_Config.bCaptureReplayNotification, sy->T("Show Replay Saved Notification")));
	replayNotice->SetEnabledPtr(&g_Config.bCaptureInstantReplay);

	// --- Video Recording ---
	parent->Add(new ItemHeader(sy->T("Video Recording")));
	parent->Add(new CheckBox(&g_Config.bCaptureShowRecordButton, sy->T("Show Recording Button")));
	parent->Add(new CheckBox(&g_Config.bCaptureRecordAudio, sy->T("Record Internal Game Audio")));
	parent->Add(new CheckBox(&g_Config.bCaptureRecIndicator, sy->T("Show REC Indicator")));
	parent->Add(new CheckBox(&g_Config.bCaptureRecTimer, sy->T("Show Recording Timer")));
	// What is on screen besides the game: the FPS/speed counter and the rollback
	// net stats, when those are switched on. Touch buttons are never recorded.
	parent->Add(new CheckBox(&g_Config.bCaptureIncludeOverlays, sy->T("Record on-screen stats (FPS, net stats)")));

	// --- Quality ---
	parent->Add(new ItemHeader(sy->T("Quality Settings")));
	static const char *resolutionChoices[] = { "480p", "720p", "1080p" };
	resolutionIndex_ = IndexOf(kResolutions, g_Config.iCaptureResolution, 1);
	PopupMultiChoice *resolution = parent->Add(new PopupMultiChoice(&resolutionIndex_, sy->T("Resolution"), resolutionChoices, 0, ARRAY_SIZE(resolutionChoices), I18NCat::SYSTEM, screenManager()));
	resolution->OnChoice.Add([this](EventParams &) {
		g_Config.iCaptureResolution = kResolutions[std::clamp(resolutionIndex_, 0, 2)];
	});
	static const char *fpsChoices[] = { "30 FPS", "60 FPS" };
	fpsIndex_ = IndexOf(kFps, g_Config.iCaptureFps, 0);
	PopupMultiChoice *fps = parent->Add(new PopupMultiChoice(&fpsIndex_, sy->T("Recording FPS"), fpsChoices, 0, ARRAY_SIZE(fpsChoices), I18NCat::SYSTEM, screenManager()));
	fps->OnChoice.Add([this](EventParams &) {
		g_Config.iCaptureFps = kFps[std::clamp(fpsIndex_, 0, 1)];
	});
	static const char *bitrateChoices[] = { "Low", "Medium", "High", "Custom" };
	parent->Add(new PopupMultiChoice(&g_Config.iCaptureBitrate, sy->T("Bitrate"), bitrateChoices, 0, ARRAY_SIZE(bitrateChoices), I18NCat::SYSTEM, screenManager()));
	PopupSliderChoice *custom = parent->Add(new PopupSliderChoice(&g_Config.iCaptureCustomBitrateKbps, 500, 50000, 8000, sy->T("Custom bitrate"), 500, screenManager(), "kbps"));
	custom->SetEnabledFunc([] { return g_Config.iCaptureBitrate == 3; });

	std::vector<std::string> encoderNames;
	std::vector<std::string> encoderValues;
	encoderNames.push_back(std::string(sy->T("Auto (recommended)")));
	encoderValues.push_back("");
	for (const std::string &name : Capture::EncoderChoices()) {
		encoderNames.push_back(name);
		encoderValues.push_back(name);
	}
	parent->Add(new PopupMultiChoiceDynamic(&g_Config.sCaptureEncoder, sy->T("Encoder"), encoderNames, I18NCat::NONE, screenManager(), &encoderValues));

	// --- Performance ---
	parent->Add(new ItemHeader(sy->T("Performance Settings")));
	parent->Add(new CheckBox(&g_Config.bCapturePerformanceProtection, sy->T("Automatic Performance Protection")));
	parent->Add(new CheckBox(&g_Config.bCaptureAdaptiveQuality, sy->T("Adaptive Recording Quality")));
	parent->Add(new CheckBox(&g_Config.bCaptureDropCaptureFramesFirst, sy->T("Drop Capture Frames Before Gameplay Frames")));

	// --- Buttons ---
	parent->Add(new ItemHeader(sy->T("Button Customization")));
	TouchControlConfig &touch = g_Config.GetTouchControlsConfig(GetDeviceOrientation());
	Choice *edit = parent->Add(new Choice(sy->T("Edit Recording Button Positions")));
	edit->OnClick.Add([this](EventParams &) {
		screenManager()->push(new TouchControlLayoutScreen(gamePath_));
	});
#if !PPSSPP_PLATFORM(ANDROID) && !PPSSPP_PLATFORM(IOS)
	parent->Add(new CheckBox(&g_Config.bCaptureDesktopButtons, sy->T("Show buttons without touch controls")));
#endif
	parent->Add(new CheckBox(&touch.touchCaptureReplayKey.show, sy->T("Show/Hide Replay Button")));
	parent->Add(new CheckBox(&touch.touchCaptureRecordKey.show, sy->T("Show/Hide Recording Button")));
	parent->Add(new PopupSliderChoiceFloat(&touch.touchCaptureRecordKey.scale, 0.4f, 2.5f, 0.92f, sy->T("Recording Button Size"), 0.05f, screenManager(), "x"));
	parent->Add(new PopupSliderChoiceFloat(&touch.touchCaptureReplayKey.scale, 0.4f, 2.5f, 0.92f, sy->T("Replay Button Size"), 0.05f, screenManager(), "x"));
	parent->Add(new PopupSliderChoiceFloat(&g_Config.fCaptureRecordButtonOpacity, 0.1f, 1.0f, 0.65f, sy->T("Recording Button Opacity"), 0.05f, screenManager()));
	parent->Add(new PopupSliderChoiceFloat(&g_Config.fCaptureReplayButtonOpacity, 0.1f, 1.0f, 0.65f, sy->T("Replay Button Opacity"), 0.05f, screenManager()));
	Choice *reset = parent->Add(new Choice(sy->T("Reset Button Layout")));
	reset->OnClick.Add([](EventParams &) {
		// -1 makes InitPadLayout place them at the defaults again, in both orientations.
		for (TouchControlConfig *cfg : { &g_Config.touchControlsLandscape, &g_Config.touchControlsPortrait }) {
			for (ConfigTouchPos *pos : { &cfg->touchCaptureReplayKey, &cfg->touchCaptureRecordKey }) {
				pos->x = -1.0f;
				pos->y = -1.0f;
				pos->scale = 0.92f;
				pos->show = true;
			}
		}
		g_Config.fCaptureReplayButtonOpacity = 0.65f;
		g_Config.fCaptureRecordButtonOpacity = 0.65f;
	});

	// --- Shortcuts ---
	parent->Add(new ItemHeader(sy->T("Shortcuts")));
	std::string replayConflict, recordConflict;
	const std::string replayKeys = DescribeShortcut(VIRTKEY_CAPTURE_REPLAY, &replayConflict);
	const std::string recordKeys = DescribeShortcut(VIRTKEY_CAPTURE_RECORD, &recordConflict);
	parent->Add(new InfoItem(sy->T("Save Instant Replay"), replayKeys));
	parent->Add(new InfoItem(sy->T("Start/Stop Recording"), recordKeys));
	// A shortcut another program reserves system-wide never reaches PPSSPP.
	for (int vkey : { (int)VIRTKEY_CAPTURE_REPLAY, (int)VIRTKEY_CAPTURE_RECORD }) {
		std::string taken = Capture::GlobalShortcutConflict(vkey);
		if (!taken.empty() && replayConflict.empty() && recordConflict.empty()) {
			if (vkey == VIRTKEY_CAPTURE_REPLAY)
				replayConflict = taken + " is reserved by another program (for example the NVIDIA overlay)";
			else
				recordConflict = taken + " is reserved by another program (for example the NVIDIA overlay)";
		}
	}
	if (!replayConflict.empty() || !recordConflict.empty()) {
		std::string warn = std::string(sy->T("Shortcut conflict")) + ": " + (replayConflict.empty() ? recordConflict : replayConflict);
		parent->Add(new TextView(warn, ALIGN_LEFT | FLAG_WRAP_TEXT, false, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 4))))->SetTextColor(0xFF4040FF);
	}
	Choice *mapping = parent->Add(new Choice(co->T("Control mapping")));
	mapping->OnClick.Add([this](EventParams &) {
		// Rebind, add a controller button, or delete to disable, in the regular
		// mapping screen (listed as "Save Instant Replay" / "Start/Stop Recording").
		screenManager()->push(new ControlMappingScreen(gamePath_));
	});

	// --- Save location ---
	parent->Add(new ItemHeader(sy->T("Save Location")));
#if PPSSPP_PLATFORM(ANDROID)
	// v1.0.5: Movies/PPSSPP (Gallery) by default; a chosen folder gets the same
	// "Instant Replay" / "Recordings" subfolders. Unwritable -> default folder.
	parent->Add(new InfoItem(sy->T("Folder"), g_Config.sCaptureDirectory.empty() ? std::string("Movies/PPSSPP (Gallery)") :
		Capture::DefaultDirectoryDescription()));
#else
	parent->Add(new InfoItem(sy->T("Folder"), Capture::DefaultDirectoryDescription()));
#endif
	if (System_GetPropertyBool(SYSPROP_HAS_FOLDER_BROWSER)) {
		Choice *browse = parent->Add(new Choice(sy->T("Change folder")));
		browse->OnClick.Add([this](EventParams &) {
			System_BrowseForFolder(GetRequesterToken(), "", Path(Capture::DefaultDirectoryDescription()), [this](std::string_view value, int) {
				g_Config.sCaptureDirectory = std::string(value);
				RecreateViews();
			});
		});
	}
	if (!g_Config.sCaptureDirectory.empty()) {
		Choice *resetDir = parent->Add(new Choice(sy->T("Use default folder")));
		resetDir->OnClick.Add([this](EventParams &) {
			g_Config.sCaptureDirectory.clear();
			RecreateViews();
		});
	}
	(void)di;
}
