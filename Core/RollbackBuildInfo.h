#pragma once

// Distribution identity of this rollback fork (shown in the PC window title;
// the Android label/versionName come from the build's Gradle properties).
#define ROLLBACK_APP_NAME "RollbackPSPTekken"
#define ROLLBACK_APP_VERSION "v1.0.6"
// What's new in this version. Shown by Check for Updates when up to date.
#define ROLLBACK_RELEASE_NOTES \
	"- Work in progress: cheaper rollbacks.\n" \
	"- Includes everything in v1.0.5."
// Name shown on the main menu logo and the intro screen.
#define ROLLBACK_BRAND_NAME ROLLBACK_APP_NAME
// One-line description under the license line on the intro screen.
#define ROLLBACK_TAGLINE "Rollback netcode for Tekken 6 on PPSSPP"
