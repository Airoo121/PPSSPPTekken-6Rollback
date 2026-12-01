#pragma once

// RollbackPSPTekken update checker and installer (Windows and Android).
//
// - At startup a silent background check (at most once per 24 hours) asks this
//   fork's GitHub Releases for the latest version. Nothing is shown; only the
//   red dot beside "Check for Updates" in System settings.
// - "Check for Updates" always checks again and opens the update dialog.
// - "Update Now" downloads the package and verifies its SHA-256 before it is
//   used. Windows: a copy of this exe applies the files after the app has
//   closed (user data such as the memstick folder is never touched), then
//   starts the new version. Android: the system package installer opens for
//   the user to approve.
//
// All calls are on the UI thread except where noted.

#include <string>
#include <vector>

#include "ppsspp_config.h"

namespace RollbackUpdater {

enum class CheckState { Idle, Checking, UpToDate, Available, Failed };
enum class InstallState { Idle, Downloading, Verifying, Launching, InstallerOpened, Failed };

struct Status {
	CheckState check = CheckState::Idle;
	InstallState install = InstallState::Idle;
	std::string installedVersion;
	std::string latestVersion;
	std::string notes;         // Plain text release notes.
	std::string checkError;
	std::string installError;
	bool hasPackage = false;   // The release has a download for this device.
	float progress = 0.0f;     // Download progress, 0..1.
};

// Windows and Android only.
bool Supported();
const char *InstalledVersion();

// From Config::Load: obeys the "check automatically" setting and 24 hours.
void StartAutomaticCheck();
// Always checks, for the "Check for Updates" dialog.
void StartManualCheck();

void StartInstall();
void CancelInstall();
// Finishes steps that must run on the UI thread (start the Windows updater
// and close, or open the Android installer). Call every frame from the dialog.
void Poll();

Status GetStatus();
// Red dot: a newer release with a package for this device is known.
bool IndicatorVisible();

#if PPSSPP_PLATFORM(WINDOWS)
// Updater mode, run by a copy of the exe from the temp folder:
// --rollback-apply-update <pid> <staging dir> <install dir> <old exe> <new exe name>
constexpr const wchar_t *APPLY_UPDATE_ARG = L"--rollback-apply-update";
int RunApplyUpdate(const std::vector<std::wstring> &args, size_t flagIndex);
#endif

}  // namespace RollbackUpdater
