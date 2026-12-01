#include "ppsspp_config.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>

#include "Common/Crypto/sha256.h"
#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/Log.h"
#include "Common/Net/HTTPRequest.h"
#include "Common/StringUtils.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/RollbackUpdate.h"
#include "Core/RollbackUpdater.h"
#include "Core/System.h"

#if PPSSPP_PLATFORM(WINDOWS)
#include <filesystem>
#include "Common/CommonWindows.h"
#include "Common/Data/Encoding/Utf8.h"
#ifdef SHARED_LIBZIP
#include <zip.h>
#else
#include "ext/libzip/zip.h"
#endif
#endif

namespace RollbackUpdater {

using RollbackUpdate::Asset;
using RollbackUpdate::Release;

namespace {

// Result of the verify/prepare step, which runs on its own thread.
struct WorkerResult {
	std::atomic<bool> done{false};
	bool ok = false;
	std::string error;
	std::string newExeName;  // Windows: the new exe inside the package.
	bool reused = false;     // Checked a file left from an earlier download.
};

// The asset being installed, so a reused file that fails its check can fall
// back to a fresh download.
Asset g_pendingAsset;
std::string g_pendingSha256;
void DownloadPackage(const Asset &asset, const std::string &sha256, bool allowReuse);

std::mutex g_mutex;
CheckState g_check = CheckState::Idle;
Release g_release;
bool g_hasPackage = false;
std::string g_checkError;
std::shared_ptr<http::Request> g_checkRequest;

InstallState g_install = InstallState::Idle;
std::string g_installError;
std::shared_ptr<http::Request> g_downloadRequest;
std::shared_ptr<WorkerResult> g_worker;
Path g_packageFile;

#if PPSSPP_PLATFORM(WINDOWS)
constexpr RollbackUpdate::Platform THIS_PLATFORM = RollbackUpdate::Platform::Windows;
#else
constexpr RollbackUpdate::Platform THIS_PLATFORM = RollbackUpdate::Platform::Android;
#endif

std::string FeedUrl() {
	return g_Config.sRollbackUpdateFeedUrl.empty() ? RollbackUpdate::LATEST_RELEASE_URL : g_Config.sRollbackUpdateFeedUrl;
}

// Plain http is only accepted for a test feed set by hand in the ini.
bool UrlAllowed(const std::string &url) {
	return startsWith(url, "https://") || (!g_Config.sRollbackUpdateFeedUrl.empty() && startsWith(url, "http://"));
}

Path UpdateDir() {
#if PPSSPP_PLATFORM(WINDOWS)
	wchar_t temp[MAX_PATH + 1]{};
	const DWORD length = GetTempPathW(MAX_PATH, temp);
	if (length == 0 || length > MAX_PATH) return Path();
	return Path(ConvertWStringToUTF8(temp)) / "RollbackPSPTekken-update";
#else
	if (g_Config.appCacheDirectory.empty()) return Path();
	return g_Config.appCacheDirectory / "updates";
#endif
}

void SetInstallFailed(const std::string &error) {
	ERROR_LOG(Log::System, "Update failed: %s", error.c_str());
	g_install = InstallState::Failed;
	g_installError = error;
	g_downloadRequest.reset();
}

void OnCheckCompleted(http::Request &request) {
	std::lock_guard<std::mutex> guard(g_mutex);
	g_checkRequest.reset();
	const int code = request.ResultCode();
	if (code == 404) {
		// No release has been published yet.
		g_release = Release();
		g_hasPackage = false;
		g_check = CheckState::UpToDate;
		g_Config.sRollbackUpdateLatest.clear();
		INFO_LOG(Log::System, "Update check: no published release");
		return;
	}
	if (code != 200) {
		g_check = CheckState::Failed;
		g_checkError = code < 0 ? "Could not connect to GitHub. Check your internet connection." :
			StringFromFormat("GitHub returned error %d. Try again later.", code);
		WARN_LOG(Log::System, "Update check failed: %d", code);
		return;
	}
	std::string data;
	request.buffer().TakeAll(&data);
	Release release;
	std::string error;
	if (!RollbackUpdate::ParseRelease(data, &release, &error)) {
		g_check = CheckState::Failed;
		g_checkError = error;
		return;
	}
	const Asset *asset = RollbackUpdate::SelectAsset(release, THIS_PLATFORM);
	const bool newer = !release.draft && !release.prerelease && RollbackUpdate::IsNewer(release.tag, ROLLBACK_APP_VERSION);
	g_release = release;
	g_hasPackage = asset != nullptr;
	g_check = newer ? CheckState::Available : CheckState::UpToDate;
	g_Config.sRollbackUpdateLatest = newer && asset ? release.tag : "";
	INFO_LOG(Log::System, "Update check: installed %s, latest %s, newer %d, package %d", ROLLBACK_APP_VERSION, release.tag.c_str(), (int)newer, (int)g_hasPackage);
}

void StartCheckRequest() {
	if (g_checkRequest) return;  // One in flight; its result serves both callers.
	g_checkRequest = g_DownloadManager.StartDownload(FeedUrl(), Path(), http::RequestFlags::Default,
		"application/vnd.github+json", "update check", [](http::Request &request) { OnCheckCompleted(request); });
	if (!g_checkRequest) {
		g_check = CheckState::Failed;
		g_checkError = "Secure connections (HTTPS) are not available on this device.";
	}
}

bool Sha256File(const Path &file, std::string *hex, int64_t *size) {
	FILE *f = File::OpenCFile(file, "rb");
	if (!f) return false;
	sha256_context ctx;
	sha256_starts(&ctx);
	std::vector<uint8_t> buffer(1024 * 1024);
	int64_t total = 0;
	size_t read;
	while ((read = fread(buffer.data(), 1, buffer.size(), f)) > 0) {
		sha256_update(&ctx, buffer.data(), (uint32_t)read);
		total += (int64_t)read;
	}
	const bool ok = !ferror(f);
	fclose(f);
	uint8_t digest[32];
	sha256_finish(&ctx, digest);
	*hex = RollbackUpdate::HexDigest(digest);
	*size = total;
	return ok;
}

#if PPSSPP_PLATFORM(WINDOWS)
std::filesystem::path WidePath(const Path &path) {
	return std::filesystem::path(ConvertUTF8ToWString(path.ToString()));
}

std::wstring ExePath() {
	std::wstring path(32768, L'\0');
	const DWORD length = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
	path.resize(length);
	return path;
}

// Unpacks the verified zip into <update dir>/staging (never memstick or other
// user data), and copies this exe out as the updater.
bool PreparePackage(const Path &zipFile, const Path &dir, WorkerResult *result) {
	int error = 0;
	zip_t *z = zip_open(zipFile.c_str(), 0, &error);
	if (!z) {
		result->error = "The downloaded package could not be opened.";
		return false;
	}
	std::vector<std::string> names;
	std::vector<zip_int64_t> indices;
	const zip_int64_t count = zip_get_num_entries(z, 0);
	for (zip_int64_t i = 0; i < count; ++i) {
		const char *name = zip_get_name(z, i, 0);
		if (!name) {
			zip_close(z);
			result->error = "The downloaded package is damaged.";
			return false;
		}
		std::string entry(name);
		if (!entry.empty() && (entry.back() == '/' || entry.back() == '\\')) continue;
		names.push_back(entry);
		indices.push_back(i);
	}
	const std::string top = RollbackUpdate::PackageTopFolder(names);
	std::vector<std::string> relative(names.size());
	int executables = 0;
	for (size_t i = 0; i < names.size(); ++i) {
		if (!RollbackUpdate::SafePackagePath(names[i], top, &relative[i])) {
			zip_close(z);
			result->error = "The downloaded package contains an unsafe file path.";
			return false;
		}
		if (RollbackUpdate::IsAppExecutable(relative[i])) {
			++executables;
			result->newExeName = relative[i];
		}
	}
	if (executables != 1) {
		zip_close(z);
		result->error = "The downloaded package does not contain the RollbackPSPTekken program.";
		return false;
	}

	const Path staging = dir / "staging";
	File::DeleteDirRecursively(staging);
	File::CreateFullPath(staging);
	std::vector<uint8_t> buffer(256 * 1024);
	uint64_t written = 0;
	for (size_t i = 0; i < names.size(); ++i) {
		if (RollbackUpdate::IsProtectedPackagePath(relative[i])) continue;
		const Path out = staging / relative[i];
		File::CreateFullPath(out.NavigateUp());
		zip_file_t *zf = zip_fopen_index(z, indices[i], 0);
		FILE *f = zf ? File::OpenCFile(out, "wb") : nullptr;
		bool ok = zf && f;
		while (ok) {
			const zip_int64_t got = zip_fread(zf, buffer.data(), buffer.size());
			if (got == 0) break;
			written += got > 0 ? (uint64_t)got : 0;
			ok = got > 0 && fwrite(buffer.data(), 1, (size_t)got, f) == (size_t)got && written < 1024ULL * 1024 * 1024;
		}
		if (f) fclose(f);
		if (zf) zip_fclose(zf);
		if (!ok) {
			zip_close(z);
			result->error = "The update could not be unpacked. Check free disk space.";
			return false;
		}
	}
	zip_close(z);

	std::error_code ec;
	std::filesystem::copy_file(ExePath(), WidePath(dir / "RollbackPSPTekken-updater.exe"), std::filesystem::copy_options::overwrite_existing, ec);
	if (ec) {
		result->error = "The updater could not be prepared.";
		return false;
	}
	return true;
}

std::wstring Quote(const std::wstring &arg) {
	std::wstring out = L"\"" + arg;
	// A trailing backslash would escape the closing quote.
	while (!out.empty() && out.back() == L'\\') out.pop_back();
	return out + L"\"";
}
#endif

void StartWorker(const Path &file, const std::string &expectedSha256, int64_t expectedSize, bool reused = false) {
	auto result = std::make_shared<WorkerResult>();
	result->reused = reused;
	g_worker = result;
	g_install = InstallState::Verifying;
	const Path dir = UpdateDir();
	std::thread([result, file, dir, expectedSha256, expectedSize]() {
		SetCurrentThreadName("UpdateVerify");
		std::string hex;
		int64_t size = 0;
		if (!Sha256File(file, &hex, &size)) {
			result->error = "The downloaded update could not be read.";
		} else if ((expectedSize > 0 && size != expectedSize) || hex != expectedSha256) {
			result->error = "The downloaded update failed verification (checksum mismatch). It was not installed.";
			File::Delete(file);
		} else {
#if PPSSPP_PLATFORM(WINDOWS)
			result->ok = PreparePackage(file, dir, result.get());
#else
			result->ok = true;
#endif
		}
		result->done = true;
	}).detach();
}

void DownloadPackage(const Asset &asset, const std::string &sha256, bool allowReuse) {
	const Path dir = UpdateDir();
	if (dir.empty() || !File::CreateFullPath(dir)) {
		SetInstallFailed("No folder is available for the download.");
		return;
	}
#if PPSSPP_PLATFORM(WINDOWS)
	g_packageFile = dir / "update.zip";
#else
	g_packageFile = dir / "RollbackPSPTekken-update.apk";
#endif
	g_pendingAsset = asset;
	g_pendingSha256 = sha256;
	// A finished download of this exact release is still here (e.g. Android
	// asked for the install permission first): check it instead of downloading
	// again. The checksum decides; a different or partial file is replaced.
	if (allowReuse && File::Exists(g_packageFile)) {
		const int64_t existing = (int64_t)File::GetFileSize(g_packageFile);
		if (existing > 0 && (asset.size <= 0 || existing == asset.size)) {
			INFO_LOG(Log::System, "Update: checking the earlier download of %s instead of downloading again", asset.name.c_str());
			StartWorker(g_packageFile, sha256, asset.size, true);
			return;
		}
	}
	File::Delete(g_packageFile, true);
	const int64_t size = asset.size;
	g_install = InstallState::Downloading;
	g_downloadRequest = g_DownloadManager.StartDownload(asset.url, g_packageFile, http::RequestFlags::Default, "application/octet-stream", "update",
		[sha256, size](http::Request &request) {
			std::lock_guard<std::mutex> guard(g_mutex);
			if (g_install != InstallState::Downloading) return;  // Cancelled.
			g_downloadRequest.reset();
			if (request.IsCancelled()) {
				g_install = InstallState::Idle;
				return;
			}
			if (request.ResultCode() != 200 || !File::Exists(g_packageFile)) {
				SetInstallFailed(request.ResultCode() < 0 ? "The download failed. Check your internet connection." :
					StringFromFormat("The download failed (error %d).", request.ResultCode()));
				return;
			}
			StartWorker(g_packageFile, sha256, size);
		});
	if (!g_downloadRequest) SetInstallFailed("Secure connections (HTTPS) are not available on this device.");
}

void DownloadPackage(const Asset &asset, const std::string &sha256) {
	DownloadPackage(asset, sha256, true);
}

}  // namespace

bool Supported() {
#if PPSSPP_PLATFORM(WINDOWS) || PPSSPP_PLATFORM(ANDROID)
	return true;
#else
	return false;
#endif
}

const char *InstalledVersion() {
	return ROLLBACK_APP_VERSION;
}

void StartAutomaticCheck() {
	if (!Supported() || !g_Config.bCheckForNewVersion) return;
	const int64_t now = (int64_t)time_now_unix_utc();
	if (!RollbackUpdate::AutoCheckDue(now, (int64_t)g_Config.uRollbackUpdateLastCheck)) return;
	std::lock_guard<std::mutex> guard(g_mutex);
	g_Config.uRollbackUpdateLastCheck = (uint64_t)now;
	StartCheckRequest();
}

void StartManualCheck() {
	if (!Supported()) return;
	std::lock_guard<std::mutex> guard(g_mutex);
	if (g_install == InstallState::Downloading || g_install == InstallState::Verifying || g_install == InstallState::Launching) return;
	g_check = CheckState::Checking;
	g_checkError.clear();
	g_install = InstallState::Idle;
	g_installError.clear();
	StartCheckRequest();
}

void StartInstall() {
	std::lock_guard<std::mutex> guard(g_mutex);
	if (g_check != CheckState::Available || !g_hasPackage) return;
	if (g_install == InstallState::Downloading || g_install == InstallState::Verifying || g_install == InstallState::Launching) return;
	g_installError.clear();
	if (PSP_IsInited()) {
		SetInstallFailed("Close the game and return to the main menu first, so nothing unsaved is lost.");
		return;
	}
	const Asset *found = RollbackUpdate::SelectAsset(g_release, THIS_PLATFORM);
	if (!found) return;
	const Asset asset = *found;
	if (!UrlAllowed(asset.url)) {
		SetInstallFailed("The update download link is not secure. It was not downloaded.");
		return;
	}
	if (!asset.sha256.empty()) {
		DownloadPackage(asset, asset.sha256);
		return;
	}
	// No digest from the API: use the checksum list attached to the release.
	const Asset *sums = RollbackUpdate::SelectChecksumAsset(g_release);
	if (!sums || !UrlAllowed(sums->url)) {
		SetInstallFailed("This release has no checksum, so the download can't be verified. It was not installed.");
		return;
	}
	g_install = InstallState::Downloading;
	g_downloadRequest = g_DownloadManager.StartDownload(sums->url, Path(), http::RequestFlags::Default, "text/plain, application/octet-stream", "update checksums",
		[asset](http::Request &request) {
			std::lock_guard<std::mutex> guard(g_mutex);
			if (g_install != InstallState::Downloading) return;
			g_downloadRequest.reset();
			if (request.IsCancelled()) {
				g_install = InstallState::Idle;
				return;
			}
			std::string text, hex;
			request.buffer().TakeAll(&text);
			if (request.ResultCode() != 200 || !RollbackUpdate::FindChecksum(text, asset.name, &hex)) {
				SetInstallFailed("The release checksum could not be read, so the download can't be verified.");
				return;
			}
			DownloadPackage(asset, hex);
		});
	if (!g_downloadRequest) SetInstallFailed("Secure connections (HTTPS) are not available on this device.");
}

void CancelInstall() {
	std::lock_guard<std::mutex> guard(g_mutex);
	if (g_install != InstallState::Downloading) return;
	g_install = InstallState::Idle;
	if (g_downloadRequest) g_downloadRequest->Cancel();
	g_downloadRequest.reset();
}

void Poll() {
	std::lock_guard<std::mutex> guard(g_mutex);
	if (g_install != InstallState::Verifying || !g_worker || !g_worker->done) return;
	const std::shared_ptr<WorkerResult> result = g_worker;
	g_worker.reset();
	if (!result->ok && result->reused) {
		// The leftover file was not this release (or incomplete): download it.
		INFO_LOG(Log::System, "Update: earlier download did not match, downloading again");
		g_installError.clear();
		DownloadPackage(g_pendingAsset, g_pendingSha256, false);
		return;
	}
	if (!result->ok) {
		SetInstallFailed(result->error);
		return;
	}
#if PPSSPP_PLATFORM(WINDOWS)
	const Path dir = UpdateDir();
	const std::wstring exe = ExePath();
	const std::filesystem::path installDir = std::filesystem::path(exe).parent_path();
	const std::wstring updater = WidePath(dir / "RollbackPSPTekken-updater.exe").wstring();
	std::wstring command = Quote(updater) + L" " + APPLY_UPDATE_ARG + L" " + std::to_wstring(GetCurrentProcessId()) + L" " +
		Quote(WidePath(dir / "staging").wstring()) + L" " + Quote(installDir.wstring()) + L" " + Quote(exe) + L" " +
		Quote(ConvertUTF8ToWString(result->newExeName));
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(updater.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.empty() ? nullptr : WidePath(dir).c_str(), &si, &pi)) {
		SetInstallFailed("The updater could not be started.");
		return;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	INFO_LOG(Log::System, "Updater started; closing for the update to %s", g_release.tag.c_str());
	g_install = InstallState::Launching;
	g_Config.Save("rollback update");
	System_ExitApp();
#else
	if (!System_InstallUpdatePackage(g_packageFile.ToString())) {
		SetInstallFailed("The Android installer could not be opened.");
		return;
	}
	g_install = InstallState::InstallerOpened;
#endif
}

Status GetStatus() {
	std::lock_guard<std::mutex> guard(g_mutex);
	Status status;
	status.check = g_check;
	status.install = g_install;
	status.installedVersion = ROLLBACK_APP_VERSION;
	status.latestVersion = g_release.tag;
	status.notes = RollbackUpdate::NotesToPlainText(g_release.notes);
	status.checkError = g_checkError;
	status.installError = g_installError;
	status.hasPackage = g_hasPackage;
	if (g_install == InstallState::Downloading && g_downloadRequest) status.progress = g_downloadRequest->Progress();
	return status;
}

bool IndicatorVisible() {
	return Supported() && !g_Config.sRollbackUpdateLatest.empty() &&
		RollbackUpdate::IsNewer(g_Config.sRollbackUpdateLatest, ROLLBACK_APP_VERSION);
}

#if PPSSPP_PLATFORM(WINDOWS)

namespace {

void UpdateLog(const std::filesystem::path &log, const std::wstring &line) {
	FILE *f = _wfopen(log.c_str(), L"a");
	if (!f) return;
	fprintf(f, "%s\n", ConvertWStringToUTF8(line).c_str());
	fclose(f);
}

bool CopyWithRetry(const std::filesystem::path &from, const std::filesystem::path &to) {
	for (int attempt = 0; attempt < 40; ++attempt) {
		std::error_code ec;
		std::filesystem::create_directories(to.parent_path(), ec);
		// CopyFileW refuses to replace a hidden or read-only file.
		const DWORD attributes = GetFileAttributesW(to.c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)))
			SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL);
		if (CopyFileW(from.c_str(), to.c_str(), FALSE)) return true;
		Sleep(250);  // The old process may still be releasing the file.
	}
	return false;
}

bool StartProgram(const std::filesystem::path &exe, const std::filesystem::path &dir) {
	std::wstring command = L"\"" + exe.wstring() + L"\"";
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return false;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

}  // namespace

int RunApplyUpdate(const std::vector<std::wstring> &args, size_t flagIndex) {
	namespace fs = std::filesystem;
	if (args.size() < flagIndex + 6) return 2;
	const DWORD pid = (DWORD)wcstoul(args[flagIndex + 1].c_str(), nullptr, 10);
	const fs::path staging = args[flagIndex + 2];
	const fs::path installDir = args[flagIndex + 3];
	const fs::path oldExe = args[flagIndex + 4];
	const std::wstring newExeName = args[flagIndex + 5];
	const fs::path work = staging.parent_path();
	const fs::path log = work / L"update.log";
	const fs::path backup = work / L"backup";
	UpdateLog(log, L"Applying update from " + staging.wstring() + L" to " + installDir.wstring());

	// Wait for RollbackPSPTekken to close completely (it saves settings first).
	if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
		WaitForSingleObject(process, 120000);
		CloseHandle(process);
	}
	Sleep(300);

	std::error_code ec;
	if (!fs::is_directory(staging, ec) || !fs::is_directory(installDir, ec) || !fs::exists(staging / newExeName, ec)) {
		UpdateLog(log, L"Missing staging, install folder or new program");
		MessageBoxW(nullptr, L"The update files are missing. RollbackPSPTekken was not changed.", L"RollbackPSPTekken update", MB_OK | MB_ICONERROR);
		StartProgram(oldExe, installDir);
		return 1;
	}

	std::vector<fs::path> files;
	for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec)) {
		if (it->is_regular_file(ec)) files.push_back(fs::relative(it->path(), staging, ec));
	}
	fs::remove_all(backup, ec);

	// Back up every file that will be replaced, so a failure can be undone.
	struct Applied { fs::path relative; bool existed; };
	std::vector<Applied> applied;
	bool ok = true;
	for (const fs::path &relative : files) {
		std::string protectedCheck = ConvertWStringToUTF8(relative.generic_wstring());
		if (RollbackUpdate::IsProtectedPackagePath(protectedCheck)) continue;
		const fs::path destination = installDir / relative;
		const bool existed = fs::exists(destination, ec);
		if (existed) {
			if (!CopyWithRetry(destination, backup / relative)) {
				UpdateLog(log, L"Backup failed: " + destination.wstring());
				ok = false;
				break;
			}
		}
		if (!CopyWithRetry(staging / relative, destination)) {
			UpdateLog(log, L"Copy failed: " + destination.wstring());
			ok = false;
			break;
		}
		applied.push_back({relative, existed});
	}

	if (!ok) {
		for (const Applied &item : applied) {
			const fs::path destination = installDir / item.relative;
			if (item.existed) CopyWithRetry(backup / item.relative, destination);
			else fs::remove(destination, ec);
		}
		UpdateLog(log, L"Update rolled back");
		MessageBoxW(nullptr, L"The update could not be installed, so the previous version was kept.\n\n"
			L"Make sure RollbackPSPTekken is in a folder you can write to, then try again.", L"RollbackPSPTekken update", MB_OK | MB_ICONERROR);
		StartProgram(oldExe, installDir);
		return 1;
	}

	const fs::path newExe = installDir / newExeName;
	if (!fs::equivalent(newExe, oldExe, ec) && fs::exists(newExe, ec)) {
		// The exe name carries the version; remove the old one so shortcuts
		// and the folder only show the new version.
		if (!DeleteFileW(oldExe.c_str())) UpdateLog(log, L"Old program kept: " + oldExe.wstring());
	}
	fs::remove_all(staging, ec);
	fs::remove_all(backup, ec);
	fs::remove(work / L"update.zip", ec);
	UpdateLog(log, L"Update installed: " + newExe.wstring());
	if (!StartProgram(newExe, installDir)) {
		MessageBoxW(nullptr, L"The update was installed, but RollbackPSPTekken could not be started. Start it from its folder.", L"RollbackPSPTekken update", MB_OK | MB_ICONWARNING);
	}
	return 0;
}

#endif

}  // namespace RollbackUpdater
