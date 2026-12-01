#include "UI/RollbackAboutScreen.h"

#include <cmath>
#include <string>
#include <vector>

#include "Common/Data/Color/RGBAUtil.h"
#include "Common/Math/curves.h"
#include "Common/System/System.h"
#include "Common/TimeUtil.h"
#include "Common/UI/Context.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/View.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/RollbackUpdate.h"
#include "Core/RollbackUpdater.h"
#include "Core/System.h"
#include "UI/MiscScreens.h"
#include "UI/RollbackUpdateScreen.h"

namespace {

// Same rolling text as About PPSSPP (drag to scroll), with long paragraphs
// wrapped to the column width.
class RollbackAboutScroller : public UI::View {
public:
	explicit RollbackAboutScroller(UI::LayoutParams *layoutParams) : UI::View(layoutParams) {}

	bool Touch(const TouchInput &touch) override {
		if (touch.id != 0)
			return false;
		if (touch.flags & TouchInputFlags::DOWN) {
			dragYStart_ = touch.y;
			dragYOffsetStart_ = dragOffset_;
		}
		if (touch.flags & TouchInputFlags::UP)
			dragYStart_ = -1.0;
		if ((touch.flags & TouchInputFlags::MOVE) && dragYStart_ >= 0.0)
			dragOffset_ = dragYOffsetStart_ + (touch.y - dragYStart_);
		return true;
	}

	void Draw(UIContext &dc) override {
		Bounds bounds = bounds_.Inset(10.0f, 10.0f);
		if (bounds.w != wrappedWidth_) {
			Wrap(dc, bounds.w - 20.0f);
			wrappedWidth_ = bounds.w;
		}
		dc.Begin();
		const int itemHeight = 36;
		const int contentsHeight = (int)lines_.size() * itemHeight + (int)bounds.h + 200;
		const float t = (float)(startTime_.ElapsedSeconds() * 60.0);
		const float yOffset = fmodf(t - (float)dragOffset_, (float)contentsHeight);
		float y = bounds.h - (yOffset < 0.0f ? yOffset + contentsHeight : yOffset);
		for (const std::string &line : lines_) {
			if (y + itemHeight >= 0.0f && y <= bounds.h && !line.empty()) {
				const float fadeLength = 64.0f;
				const float alpha = linearInOut((int)y, 64, (int)(bounds.h - fadeLength * 2.0f), 64);
				if (alpha > 0.0f) {
					dc.SetFontScale(ease(alpha), ease(alpha));
					dc.DrawText(line, bounds.centerX(), y + bounds.y, colorAlpha(dc.GetTheme().infoStyle.fgColor, alpha), ALIGN_HCENTER);
					dc.SetFontScale(1.0f, 1.0f);
				}
			}
			y += itemHeight;
		}
		dc.Flush();
	}

private:
	void Wrap(UIContext &dc, float maxWidth) {
		const std::string version = std::string(ROLLBACK_APP_NAME) + " " + ROLLBACK_APP_VERSION;
		const std::vector<std::string> paragraphs = {
			version,
			"",
			"Tekken 6 Rollback PPSSPP is a custom fork of the original PPSSPP emulator, developed to enhance the online multiplayer experience of Tekken 6 through GGPO-based rollback netcode.",
			"",
			"This project introduces modern networking features, including automatic input delay adjustment, customizable rollback profiles, real-time network statistics, and improved multiplayer communication.",
			"",
			"Our goal is to provide smoother, more responsive, and more enjoyable online matches while preserving the performance, compatibility, and core functionality of the original PPSSPP emulator.",
			"",
			"",
			"Developed and maintained by",
			"Airoo101",
			"",
			"With development assistance from",
			"Claude (Anthropic)",
			"",
			"",
			"Special thanks to Henrik Rydg\xC3\xA5rd (hrydgard) and the entire PPSSPP development team for creating and maintaining the original open-source emulator that made this project possible.",
			"",
			"Original PPSSPP:",
			"https://www.ppsspp.org/",
			"",
			"",
			"Tekken 6 Rollback PPSSPP is an independent, unofficial modification and is not affiliated with the original PPSSPP development team or Bandai Namco Entertainment.",
		};
		const FontStyle &font = dc.GetFontStyle();
		lines_.clear();
		for (const std::string &paragraph : paragraphs) {
			if (paragraph.empty()) {
				lines_.emplace_back();
				continue;
			}
			std::string line;
			size_t start = 0;
			while (start < paragraph.size()) {
				size_t end = paragraph.find(' ', start);
				if (end == std::string::npos) end = paragraph.size();
				const std::string word = paragraph.substr(start, end - start);
				const std::string candidate = line.empty() ? word : line + " " + word;
				float w = 0.0f, h = 0.0f;
				dc.MeasureText(font, 1.0f, 1.0f, candidate, &w, &h);
				if (w > maxWidth && !line.empty()) {
					lines_.push_back(line);
					line = word;
				} else {
					line = candidate;
				}
				start = end + 1;
			}
			if (!line.empty()) lines_.push_back(line);
		}
	}

	std::vector<std::string> lines_;
	float wrappedWidth_ = -1.0f;
	Instant startTime_ = Instant::Now();
	double dragYStart_ = -1.0;
	double dragOffset_ = 0.0;
	double dragYOffsetStart_ = 0.0;
};

}  // namespace

void RollbackAboutScreen::CreateDialogViews(UI::ViewGroup *parent) {
	using namespace UI;
	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;
	constexpr float columnWidth = 265.0f;

	LinearLayout *left;
	LinearLayout *right;
	if (portrait) {
		parent->Add(new RollbackAboutScroller(new LinearLayoutParams(1.0f)));
		LinearLayout *columns = parent->Add(new LinearLayout(ORIENT_HORIZONTAL));
		left = columns->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(columnWidth, WRAP_CONTENT, Margins(10))));
		columns->Add(new Spacer(ORIENT_VERTICAL, new LinearLayoutParams(1.0f)));
		right = columns->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(columnWidth, WRAP_CONTENT, Margins(10))));
	} else {
		LinearLayout *columns = parent->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(1.0f)));
		left = columns->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(columnWidth, FILL_PARENT, Margins(10))));
		left->Add(new Spacer(0.0f, new LinearLayoutParams(1.0f)));
		columns->Add(new RollbackAboutScroller(new LinearLayoutParams(WRAP_CONTENT, FILL_PARENT, 1.0f)));
		right = columns->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(columnWidth, FILL_PARENT, Margins(10))));
		right->Add(new Spacer(0.0f, new LinearLayoutParams(1.0f)));
	}

	left->Add(new Choice("www.ppsspp.org", ImageID("I_LINK_OUT")))->OnClick.Add([](EventParams &) {
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/");
	});
	// The original PPSSPP credits and license.
	left->Add(new Choice("About PPSSPP", ImageID("I_INFO")))->OnClick.Add([this](EventParams &) {
		screenManager()->push(new CreditsScreen());
	});
	right->Add(new Choice("Releases", ImageID("I_LINK_OUT")))->OnClick.Add([](EventParams &) {
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, std::string("https://github.com/") + RollbackUpdate::GITHUB_REPO + "/releases");
	});
	if (RollbackUpdater::Supported()) {
		right->Add(new Choice("Check for Updates", ImageID("I_DOWNLOAD")))->OnClick.Add([this](EventParams &) {
			RollbackUpdater::StartManualCheck();
			screenManager()->push(new RollbackUpdateScreen());
		});
	}
}

void RollbackAboutScreen::update() {
	UISimpleBaseDialogScreen::update();
	UpdateUIState(UISTATE_MENU);
}
