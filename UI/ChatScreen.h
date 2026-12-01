#pragma once

#include <string>
#include <string_view>

#include "ppsspp_config.h"
#include "Common/UI/UIScreen.h"

namespace UI {
class StickyChoice;
}

class ChatMenu : public UI::AnchorLayout {
public:
	ChatMenu(int token, const Bounds &screenBounds, ScreenManager *screenManager, UI::LayoutParams *lp = nullptr)
		: UI::AnchorLayout(lp), screenManager_(screenManager), token_(token), screenBounds_(screenBounds) {
		CreateSubviews(screenBounds);
	}
	void Update() override;
	bool SubviewFocused(UI::View *view) override;

	void Close();

	bool Contains(float x, float y) const {
		if (box_)
			return box_->GetBounds().Contains(x, y);
		return false;
	}

private:
	void CreateSubviews(const Bounds &screenBounds);
	void CreateContents(UI::ViewGroup *parent);
	void UpdateChat();

	void OnAskForChatMessage(UI::EventParams &e);

	void OnSubmitMessage(UI::EventParams &e);

	// v0.8 Tekken 6 only: LOBBY | GLOBAL tabs. Other games keep the original chat.
	void SelectTab(int tab);
	void RefreshTabLabels();
	void RefreshStatus(bool force);
	int Channel() const;
	int ChangeID() const;
	bool CanSend() const { return !tekken_ || canSend_; }
	static void SubmitTo(int channel, std::string_view text);

	UI::TextEdit *chatEdit_ = nullptr;
	UI::ScrollView *scroll_ = nullptr;
	UI::LinearLayout *chatVert_ = nullptr;
	UI::ViewGroup *box_ = nullptr;
	ScreenManager *screenManager_;

	int chatChangeID_ = 0;
	bool toBottom_ = true;
	bool promptInput_ = false;
	int token_;
	std::string messageTemp_;
	UI::Clickable *chatButton_ = nullptr;

	Bounds screenBounds_;
	bool tekken_ = false;
	bool canSend_ = true;
	double nextStatus_ = 0.0;
	double nextGameCheck_ = 0.0;
	bool wasOpen_ = false;  // To notice the chat opening (it then starts on GLOBAL).
	std::string statusText_;
	UI::StickyChoice *tabButtons_[2] = {};
	std::string tabLabels_[2];
	UI::TextView *status_ = nullptr;
};
