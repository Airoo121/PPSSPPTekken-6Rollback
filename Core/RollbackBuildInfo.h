#pragma once

// Distribution identity of this rollback fork (shown in the PC window title;
// the Android label/versionName come from the build's Gradle properties).
#define ROLLBACK_APP_NAME "RollbackPSPTekken"
#define ROLLBACK_APP_VERSION "v1.0.6.2"
// What's new in this version. Shown by Check for Updates when up to date.
#define ROLLBACK_RELEASE_NOTES \
	"- Report a Problem (main menu): makes a .zip of your rollback logs with IPs, player names and chat removed, then opens GitHub to attach it.\n" \
	"- Open the original Tekken 6 USA game: the lobby system, rank overlay and all stages are added automatically.\n" \
	"- Lobby picker: highlight BATTLE LOBBY and press L/R for ROLLBACK LOBBY, BTLLOBBY or Room 01-20.\n" \
	"- LAN/VPN play: the built-in ad hoc server now includes the rollback relay.\n" \
	"- Rollback is the same as v1.0.6. Includes everything in v1.0.6 and v1.0.6.1."
// Name shown on the main menu logo and the intro screen.
#define ROLLBACK_BRAND_NAME ROLLBACK_APP_NAME
// One-line description under the license line on the intro screen.
#define ROLLBACK_TAGLINE "Rollback netcode for Tekken 6 on PPSSPP"
