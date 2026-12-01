#include <ctype.h>
#include "ppsspp_config.h"

#include "Common/UI/Root.h"
#include "Common/UI/Context.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/ScrollView.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/TabHolder.h"
#include "Common/UI/UI.h"

#include "Common/Data/Text/I18n.h"
#include "Common/File/FileUtil.h"  // For the localtime_r shim on Windows.
#include "Common/Data/Encoding/Utf8.h"
#include "Common/System/Request.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HLE/proAdhoc.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/Tekken6Chat.h"
#include "UI/ChatScreen.h"
#include "UI/PopupScreens.h"

// Tekken 6 channels. -1 is the original single chat (every other game).
enum { CHAT_ORIGINAL = -1, CHAT_LOBBY = 0, CHAT_GLOBAL = 1 };
// Kept while the app runs, so reopening the chat keeps the tab and positions.
static int g_chatTab = CHAT_GLOBAL;  // GLOBAL is the default, and every open starts there.
static float g_chatScroll[2] = {};
static int g_chatSeen[2] = {-1, -1};
static int g_chatSeenIncoming[2] = {-1, -1};  // Received messages already looked at, per tab.

static int IncomingCount(int tab) {
	return tab == CHAT_LOBBY ? GetTekkenLobbyIncoming() : GetServerChatMessageCount();
}

static bool IsTekken6Running() {
	return Tekken6Chat::IsTekken6DiscID(g_paramSFO.GetDiscID());
}

int ChatMenu::Channel() const {
	return tekken_ ? g_chatTab : CHAT_ORIGINAL;
}

int ChatMenu::ChangeID() const {
	return Channel() == CHAT_LOBBY ? GetTekkenLobbyChangeID() : GetChatChangeID();
}

void ChatMenu::SubmitTo(int channel, std::string_view text) {
	if (channel == CHAT_LOBBY) {
		sendTekkenLobbyChat(text);
	} else if (channel == CHAT_GLOBAL) {
		sendTekkenGlobalChat(text);
	} else {
		sendChat(text);
	}
}

void ChatMenu::CreateContents(UI::ViewGroup *parent) {
	using namespace UI;
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	// Tekken 6: the tabs and status line take ~110 of the original 400, so the
	// window keeps its size and the input and quick chat stay on screen.
	LinearLayout *outer = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, tekken_ ? 290 : 400));
	scroll_ = outer->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0)));
	LinearLayout *bottom = outer->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));

	chatButton_ = nullptr;
	chatEdit_ = nullptr;
	chatVert_ = nullptr;

	if (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) == DEVICE_TYPE_DESKTOP) {
		// We have direct keyboard input.
		chatEdit_ = bottom->Add(new TextEdit("", n->T("Chat message"), n->T("Chat Here"), new LinearLayoutParams(1.0, Gravity::G_VCENTER)));
		chatEdit_->SetPadding(Margins(12, 16));
		Choice *send = bottom->Add(new Choice(ImageID("I_SEND"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
		send->OnClick.Handle(this, &ChatMenu::OnSubmitMessage);
		send->SetImageScale(0.8f);
		chatEdit_->OnEnter.Handle(this, &ChatMenu::OnSubmitMessage);
		if (tekken_) send->SetEnabledFunc([this]() { return CanSend(); });
	} else {
		// If we have a native input box, like on Android, or at least we can do a popup text input with our UI...
		chatButton_ = bottom->Add(new Choice(n->T("Chat message"), new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
		chatButton_->OnClick.Handle(this, &ChatMenu::OnAskForChatMessage);
		if (tekken_) chatButton_->SetEnabledFunc([this]() { return CanSend(); });
	}

	if (g_Config.bEnableQuickChat) {
		LinearLayout *quickChat = outer->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
		for (int i = 0; i < 5; i++) {
			std::string name = std::to_string(i + 1);
			Button *button = quickChat->Add(new Button(name, new LinearLayoutParams(1.0)));
			// The selected tab decides where a quick chat goes.
			button->OnClick.Add([this, i](UI::EventParams &e) {
				if (CanSend())
					SubmitTo(Channel(), g_Config.sQuickChat[i]);
			});
			if (tekken_) button->SetEnabledFunc([this]() { return CanSend(); });
		}
	}
	chatVert_ = scroll_->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	chatVert_->SetSpacing(0);
	if (tekken_) {
		// Each tab keeps its own scroll position.
		scroll_->RememberPosition(&g_chatScroll[g_chatTab]);
	}
	parent->Add(outer);
}

void ChatMenu::CreateSubviews(const Bounds &screenBounds) {
	using namespace UI;

	float width = 550.0f;
	tabButtons_[0] = tabButtons_[1] = nullptr;
	tabLabels_[0].clear(); tabLabels_[1].clear();
	status_ = nullptr;
	statusText_.clear();
	tekken_ = IsTekken6Running();

	switch (g_Config.iChatScreenPosition) {
	// the chat screen size is still static 280x240 need a dynamic size based on device resolution
	case 0:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, 280, NONE, NONE, 240, Centering::Both));
		break;
	case 1:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, screenBounds.centerX(), NONE, NONE, 240, Centering::Both));
		break;
	case 2:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, NONE, NONE, 280, 240, Centering::Both));
		break;
	case 3:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, 280, 240, NONE, NONE, Centering::Both));
		break;
	case 4:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, screenBounds.centerX(), 240, NONE, NONE, Centering::Both));
		break;
	case 5:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, NONE, 240, 280, NONE, Centering::Both));
		break;
	default:
		box_ = nullptr;
		break;
	}

	if (box_) {
		Add(box_);
		box_->SetBG(UI::Drawable(0x99303030));
		box_->SetHasDropShadow(false);

		auto n = GetI18NCategory(I18NCat::NETWORKING);
		View *title = new PopupHeader(std::string(n->T("Chat")) + ": " + g_Config.sNickName);
		box_->Add(title);

		if (tekken_) {
			// Two equal tabs inside the window and one status line; the rest is
			// the original window.
			LinearLayout *tabs = box_->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			tabs->SetSpacing(0.0f);
			const char *titles[2] = {"LOBBY", "GLOBAL"};
			// Shown as GLOBAL | LOBBY; buttons stay indexed by tab id.
			const int order[2] = {CHAT_GLOBAL, CHAT_LOBBY};
			for (int i : order) {
				if (g_chatSeenIncoming[i] < 0) g_chatSeenIncoming[i] = IncomingCount(i);
				tabButtons_[i] = tabs->Add(new StickyChoice(titles[i], "", new LinearLayoutParams(0.0f, WRAP_CONTENT, 1.0f)));
				tabButtons_[i]->SetCentered(true);
				tabButtons_[i]->OnClick.Add([this, i](UI::EventParams &) { SelectTab(i); });
				if (i == g_chatTab) tabButtons_[i]->Press();
			}
			RefreshTabLabels();
			status_ = box_->Add(new TextView("", ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			status_->SetTextColor(0xFFBDBDBD);
			status_->SetPadding(Margins(10, 2));
		}

		CreateContents(box_);
	}

	RefreshStatus(true);
	chatChangeID_ = ChangeID();
	UpdateChat();
}

void ChatMenu::RefreshTabLabels() {
	static const char *titles[2] = {"LOBBY", "GLOBAL"};
	for (int i = 0; i < 2; ++i) {
		if (!tabButtons_[i])
			continue;
		// Unread messages on the other tab: "GLOBAL (3)".
		const int unread = i == g_chatTab ? 0 : IncomingCount(i) - g_chatSeenIncoming[i];
		std::string label = titles[i];
		if (unread > 0)
			label += " (" + std::to_string(unread > 99 ? 99 : unread) + ")";
		if (label != tabLabels_[i]) {
			tabLabels_[i] = label;
			tabButtons_[i]->SetText(label);
		}
	}
}

void ChatMenu::SelectTab(int tab) {
	tab = tab == CHAT_GLOBAL ? CHAT_GLOBAL : CHAT_LOBBY;
	// Keep exactly the selected tab highlighted (a click releases sticky buttons).
	for (int i = 0; i < 2; ++i) {
		if (!tabButtons_[i]) continue;
		if (i == tab) tabButtons_[i]->Press(); else tabButtons_[i]->Release();
	}
	if (!tekken_ || tab == g_chatTab)
		return;
	g_chatTab = tab;
	RefreshStatus(true);
	chatChangeID_ = ChangeID();
	const bool unchanged = g_chatSeen[tab] == chatChangeID_;
	UpdateChat();
	if (scroll_) {
		scroll_->RememberPosition(&g_chatScroll[tab]);
		// Back where it was, unless new lines arrived there meanwhile.
		toBottom_ = !unchanged;
	}
}

void ChatMenu::RefreshStatus(bool force) {
	if (!tekken_)
		return;
	const double now = time_now_d();
	if (!force && now < nextStatus_)
		return;
	nextStatus_ = now + 0.5;
	std::string text;
	if (g_chatTab == CHAT_LOBBY) {
		// LOBBY: the room group's server chat (its players only).
		const TekkenLobbyChatStatus2 lobby = GetTekkenLobbyChatStatus();
		canSend_ = lobby.inRoom;
		if (!lobby.connected) {
			text = "Not connected to the Ad Hoc server.";
		} else if (!lobby.inRoom) {
			text = "You are not currently in a match room.";
		} else {
			text = "Room " + lobby.group + " - " + std::to_string(lobby.players) + (lobby.players == 1 ? " player" : " players");
		}
	} else {
		const TekkenGlobalChatStatus global = GetTekkenGlobalChatStatus();
		canSend_ = global.canSend;
		if (!global.connected) {
			text = "Not connected to the Ad Hoc server.";
		} else if (global.group.empty()) {
			text = "Not in a lobby yet.";
		} else {
			// The server delivers chat to everyone in the same lobby group; in
			// another lobby the bridge adds BTLLOBBY.
			const std::string players = std::to_string(global.players) + (global.players == 1 ? " player" : " players");
			if (global.inGlobal)
				text = "BTLLOBBY - " + players + " connected";
			else if (global.bridged)
				text = "BTLLOBBY (you are in room " + global.group + ")";
			else
				text = "Connecting to BTLLOBBY...";
		}
	}
	if (status_ && text != statusText_) {
		statusText_ = text;
		status_->SetText(text);
	}
}

void ChatMenu::OnSubmitMessage(UI::EventParams &e) {
	if (!CanSend())
		return;  // Keep the text: it can be sent once this tab is available.
	std::string chat = chatEdit_->GetText();
	chatEdit_->SetText("");
	chatEdit_->SetFocus(UI::FocusFlags::CAUSE_FORCED);
	SubmitTo(Channel(), chat);
}

void ChatMenu::OnAskForChatMessage(UI::EventParams &e) {
	auto n = GetI18NCategory(I18NCat::NETWORKING);

	using namespace UI;

	if (!CanSend())
		return;
	// The message goes to the tab that was selected when it was started.
	const int channel = Channel();
	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG)) {
		System_InputBoxGetString(token_, n->T("Chat"), "", false, [channel](std::string_view value, int) {
			SubmitTo(channel, value);
		});
	} else {
		// We need to pop up a UI inputbox.
		messageTemp_.clear();
		TextEditPopupScreen *popupScreen = new TextEditPopupScreen(&messageTemp_, "", n->T("Chat message"), 256);
		if (System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
			popupScreen->SetAlignTop(true);
		}
		popupScreen->OnChange.Add([=](UI::EventParams &e) {
			SubmitTo(channel, messageTemp_);
		});
		popupScreen->SetPopupOrigin(chatButton_);
		screenManager_->push(popupScreen);
	}
}

void ChatMenu::UpdateChat() {
	using namespace UI;
	if (chatVert_ != nullptr) {
		chatVert_->Clear(); //read Access violation is proadhoc.cpp use NULL_->Clear() pointer?
		// Separate histories: LOBBY never shows GLOBAL lines and vice versa.
		std::vector<ChatLogEntry> chatLog = Channel() == CHAT_LOBBY ? getTekkenLobbyLog() : getChatLog();
		if (Channel() >= 0)
			g_chatSeen[Channel()] = chatChangeID_;
		for (const auto &entry : chatLog) {
			const std::string &i = entry.text;
			uint32_t namecolor = 0x29B6F6;
			uint32_t textcolor = 0xFFFFFF;
			uint32_t infocolor = 0xFDD835;
			uint32_t timecolor = 0x9E9E9E;

			std::string name = g_Config.sNickName;
			std::string displayname = i.substr(0, i.find(':'));

			if (name.substr(0, 8) == displayname) {
				namecolor = 0xE53935;
			}

			std::string timestamp;
			if (g_Config.bChatTimestamps) {
				char buf[16];
				tm localTime;
				localtime_r(&entry.timestamp, &localTime);
				if (strftime(buf, sizeof(buf), "%H:%M ", &localTime)) {
					timestamp = buf;
				}
			}

			if (i.length() <= displayname.length() || i[displayname.length()] != ':') {
				// Info line - no name to color separately, so the timestamp can just go in the text.
				TextView *v = chatVert_->Add(new TextView(timestamp + i, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
				v->SetTextColor(0xFF000000 | infocolor);
			} else {
				LinearLayout *line = chatVert_->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, FILL_PARENT)));
				line->SetSpacing(0.0f);
				if (!timestamp.empty()) {
					TextView *timeView = line->Add(new TextView(timestamp, ALIGN_LEFT, true, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, 0.0f)));
					timeView->SetTextColor(0xFF000000 | timecolor);
				}
				TextView *nameView = line->Add(new TextView(displayname, ALIGN_LEFT, true, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, 0.0f)));
				nameView->SetTextColor(0xFF000000 | namecolor);

				std::string chattext = i.substr(displayname.length());
				TextView *chatView = line->Add(new TextView(chattext, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
				chatView->SetTextColor(0xFF000000 | textcolor);
			}
		}
		toBottom_ = true;
	}
}

void ChatMenu::Update() {
	AnchorLayout::Update();
	if (scroll_ && toBottom_) {
		toBottom_ = false;
		scroll_->ScrollToBottom();
	}

	// The game may finish booting after this window was created.
	const double now = time_now_d();
	if (now >= nextGameCheck_) {
		nextGameCheck_ = now + 1.0;
		if (IsTekken6Running() != tekken_) {
			const UI::Visibility visibility = GetVisibility();
			Clear();
			box_ = nullptr; scroll_ = nullptr; chatVert_ = nullptr; chatEdit_ = nullptr; chatButton_ = nullptr;
			CreateSubviews(screenBounds_);
			SetVisibility(visibility);
			return;
		}
	}
	// Every time the chat opens, start on GLOBAL.
	const bool open = GetVisibility() != UI::V_GONE;
	if (open && !wasOpen_ && tekken_)
		SelectTab(CHAT_GLOBAL);
	wasOpen_ = open;
	RefreshStatus(false);
	if (tekken_) {
		if (GetVisibility() != UI::V_GONE)
			g_chatSeenIncoming[g_chatTab] = IncomingCount(g_chatTab);
		RefreshTabLabels();
	}

	if (chatChangeID_ != ChangeID()) {
		chatChangeID_ = ChangeID();
		UpdateChat();
	}

// TODO: This check looks outdated.
#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	// Could remove the fullscreen check here, it works now.
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	if (promptInput_ && g_Config.bBypassOSKWithKeyboard && !g_Config.bFullScreen) {
		const int channel = Channel();
		if (CanSend()) {
			System_InputBoxGetString(token_, n->T("Chat"), n->T("Chat Here"), false, [channel](std::string_view value, int) {
				SubmitTo(channel, value);
			});
		}
		promptInput_ = false;
	}
#endif
}

bool ChatMenu::SubviewFocused(UI::View *view) {
	if (!AnchorLayout::SubviewFocused(view))
		return false;

	promptInput_ = true;
	return true;
}

void ChatMenu::Close() {
	SetVisibility(UI::V_GONE);
}
