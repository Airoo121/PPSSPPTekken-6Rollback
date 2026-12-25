#pragma once

// Distribution identity of this rollback fork (shown in the PC window title;
// the Android label/versionName come from the build's Gradle properties).
#define ROLLBACK_APP_NAME "RollbackPSPTekken"
#define ROLLBACK_APP_VERSION "v1.0.7.1"
// What's new in this version. Shown by Check for Updates when up to date.
#define ROLLBACK_RELEASE_NOTES \
	"New in v1.0.7.1:\n" \
	"- Fixed choppy sound in online matches (each rollback cut a piece out of the sound).\n" \
	"- Fixed the 6 second freeze that sometimes came after a round (best when both players update).\n" \
	"New in v1.0.7:\n" \
	"- Lower online input lag, with smoother and lighter rollback on PC and phones.\n" \
	"- Shorter freezes when the connection drops for a moment.\n" \
	"- New delay table for Standard, and very high ping support with Prioritize Fluidity.\n" \
	"- Modded Tekken 6 ISOs keep their own features and get the lobby features and any missing maps that fit.\n" \
	"- New main screen look. Network statistics have opacity, size and a transparent background.\n" \
	"- Mishima Estate in Practice, and the Practice stage (Wall On / Wall Off) in multiplayer.\n" \
	"- The intro movies play smoothly, and the sound no longer breaks up when the connection stops.\n" \
	"- Report a Problem: a readable match summary, and more private data removed.\n" \
	"- UDP: connect to the ad hoc server by UDP, or try a direct UDP connection between players."
// Name shown on the main menu logo and the intro screen.
#define ROLLBACK_BRAND_NAME ROLLBACK_APP_NAME
// One-line description under the license line on the intro screen.
#define ROLLBACK_TAGLINE "Rollback netcode for Tekken 6 on PPSSPP"
