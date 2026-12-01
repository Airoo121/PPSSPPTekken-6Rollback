#pragma once

// RollbackPSPTekken update checker: pure logic (no network, no UI), so the
// unit tests can check versions, release parsing, asset choice, checksums,
// the 24 hour automatic check and safe zip paths.
//
// Releases come from this fork's GitHub Releases, never from ppsspp.org.

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Common/Data/Format/JSONReader.h"

namespace RollbackUpdate {

constexpr const char *GITHUB_REPO = "Airoo121/PPSSPPTekken-6Rollback";
constexpr const char *LATEST_RELEASE_URL = "https://api.github.com/repos/Airoo121/PPSSPPTekken-6Rollback/releases/latest";
constexpr int64_t AUTO_CHECK_INTERVAL_SECONDS = 24 * 60 * 60;

enum class Platform { Windows, Android };

// "v0.10.0", "0.9", "V1.2.3.4". Pre-release or build suffixes ("-beta",
// "+abc") end the number. Returns false if there is no leading number.
inline bool ParseVersion(std::string_view text, std::vector<int> *parts) {
	parts->clear();
	size_t i = 0;
	while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
	if (i < text.size() && (text[i] == 'v' || text[i] == 'V')) ++i;
	while (i < text.size()) {
		if (!isdigit((unsigned char)text[i])) return false;
		long long value = 0;
		while (i < text.size() && isdigit((unsigned char)text[i])) {
			value = value * 10 + (text[i] - '0');
			if (value > 1000000) return false;
			++i;
		}
		parts->push_back((int)value);
		if (parts->size() > 4) return false;
		if (i < text.size() && text[i] == '.') {
			++i;
			continue;
		}
		break;
	}
	return !parts->empty();
}

// <0, 0, >0 like strcmp. Missing parts count as 0, so v0.9 == v0.9.0.
inline int CompareVersions(const std::vector<int> &a, const std::vector<int> &b) {
	const size_t n = a.size() > b.size() ? a.size() : b.size();
	for (size_t i = 0; i < n; ++i) {
		const int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
		if (x != y) return x < y ? -1 : 1;
	}
	return 0;
}

// True only if both versions parse and latest is strictly newer.
inline bool IsNewer(std::string_view latest, std::string_view installed) {
	std::vector<int> a, b;
	return ParseVersion(latest, &a) && ParseVersion(installed, &b) && CompareVersions(a, b) > 0;
}

struct Asset {
	std::string name;
	std::string url;
	std::string sha256;  // Lowercase hex from the API digest, or empty.
	int64_t size = 0;
};

struct Release {
	std::string tag;
	std::string name;
	std::string notes;
	bool draft = false;
	bool prerelease = false;
	std::vector<Asset> assets;
};

inline bool IsHex64(std::string_view s) {
	if (s.size() != 64) return false;
	for (char c : s) {
		if (!isxdigit((unsigned char)c)) return false;
	}
	return true;
}

inline std::string Lower(std::string_view s) {
	std::string out(s);
	for (char &c : out) c = (char)tolower((unsigned char)c);
	return out;
}

// GitHub asset digests look like "sha256:<64 hex>".
inline bool ParseDigest(std::string_view digest, std::string *hex) {
	const std::string_view prefix = "sha256:";
	if (digest.size() != prefix.size() + 64 || Lower(digest.substr(0, prefix.size())) != prefix) return false;
	const std::string_view value = digest.substr(prefix.size());
	if (!IsHex64(value)) return false;
	*hex = Lower(value);
	return true;
}

// Parses one GitHub "release" object (the /releases/latest response).
inline bool ParseRelease(std::string_view jsonText, Release *out, std::string *error) {
	*out = Release();
	json::JsonReader reader(jsonText.data(), jsonText.size());
	if (!reader.ok()) {
		if (error) *error = "The release information could not be read.";
		return false;
	}
	const json::JsonGet root = reader.root();
	if (!root || !root.getString("tag_name", &out->tag) || out->tag.empty()) {
		if (error) *error = "The release information has no version.";
		return false;
	}
	root.getString("name", &out->name);
	root.getString("body", &out->notes);
	out->draft = root.getBoolOr("draft", false);
	out->prerelease = root.getBoolOr("prerelease", false);
	if (const JsonNode *assets = root.getArray("assets")) {
		for (const JsonNode *node : assets->value) {
			const json::JsonGet item = node->value;
			Asset asset;
			if (!item.getString("name", &asset.name) || !item.getString("browser_download_url", &asset.url)) continue;
			asset.size = (int64_t)item.getFloat("size", 0.0);
			std::string digest;
			if (item.getString("digest", &digest)) ParseDigest(digest, &asset.sha256);
			out->assets.push_back(asset);
		}
	}
	return true;
}

inline bool EndsWith(const std::string &s, std::string_view suffix) {
	return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// The Windows package is a .zip with "windows" in its name; Android is an
// .apk with "android" in its name. Debug and symbol files are never chosen.
inline const Asset *SelectAsset(const Release &release, Platform platform) {
	for (const Asset &asset : release.assets) {
		const std::string name = Lower(asset.name);
		if (name.find("debug") != std::string::npos || name.find("symbol") != std::string::npos || name.find("pdb") != std::string::npos)
			continue;
		if (platform == Platform::Windows && EndsWith(name, ".zip") && name.find("windows") != std::string::npos)
			return &asset;
		if (platform == Platform::Android && EndsWith(name, ".apk") && name.find("android") != std::string::npos)
			return &asset;
	}
	return nullptr;
}

// A checksum list attached to the release ("SHA256SUMS", "SHA256SUMS.txt"
// or "<anything>.sha256"), used when the API has no digest for the asset.
inline const Asset *SelectChecksumAsset(const Release &release) {
	for (const Asset &asset : release.assets) {
		const std::string name = Lower(asset.name);
		if (name == "sha256sums" || name == "sha256sums.txt" || EndsWith(name, ".sha256"))
			return &asset;
	}
	return nullptr;
}

// "<hex>  <name>" or "<hex> *<name>" lines (sha256sum output).
inline bool FindChecksum(std::string_view sums, std::string_view assetName, std::string *hex) {
	size_t start = 0;
	while (start < sums.size()) {
		size_t end = sums.find('\n', start);
		if (end == std::string_view::npos) end = sums.size();
		std::string_view line = sums.substr(start, end - start);
		start = end + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
		if (line.size() < 66 || !IsHex64(line.substr(0, 64)) || (line[64] != ' ' && line[64] != '\t')) continue;
		std::string_view name = line.substr(65);
		while (!name.empty() && (name.front() == ' ' || name.front() == '\t' || name.front() == '*')) name.remove_prefix(1);
		if (name == assetName) {
			*hex = Lower(line.substr(0, 64));
			return true;
		}
	}
	return false;
}

// At most one automatic check per 24 hours. A clock that moved backwards
// allows a check instead of blocking it for a long time.
inline bool AutoCheckDue(int64_t now, int64_t lastCheck) {
	return lastCheck <= 0 || now < lastCheck || now - lastCheck >= AUTO_CHECK_INTERVAL_SECONDS;
}

// Turns a zip entry into a safe relative path inside the package: forward
// slashes, the single top-level folder of the package removed, no absolute
// paths, drive letters, "." or ".." parts. Directories return false.
inline bool SafePackagePath(std::string_view entry, std::string_view topFolder, std::string *relative) {
	std::string path(entry);
	for (char &c : path) {
		if (c == '\\') c = '/';
	}
	if (path.empty() || path.back() == '/' || path.front() == '/' || path.find(':') != std::string::npos) return false;
	if (!topFolder.empty()) {
		const std::string prefix = std::string(topFolder) + "/";
		if (path.compare(0, prefix.size(), prefix) != 0) return false;
		path = path.substr(prefix.size());
	}
	size_t start = 0;
	while (start <= path.size()) {
		size_t end = path.find('/', start);
		if (end == std::string::npos) end = path.size();
		const std::string part = path.substr(start, end - start);
		if (part.empty() || part == "." || part == "..") return false;
		start = end + 1;
	}
	*relative = path;
	return true;
}

// The package's single top-level folder ("RollbackPSPTekken v0.10.0"), or
// empty when files sit at the zip root (nothing to strip).
inline std::string PackageTopFolder(const std::vector<std::string> &entries) {
	std::string folder;
	for (std::string entry : entries) {
		for (char &c : entry) {
			if (c == '\\') c = '/';
		}
		const size_t slash = entry.find('/');
		if (slash == std::string::npos) return "";  // A file at the root.
		const std::string first = entry.substr(0, slash);
		if (folder.empty()) folder = first;
		else if (folder != first) return "";  // Several top folders.
	}
	return folder;
}

// Never written by an update: user data lives here.
inline bool IsProtectedPackagePath(std::string_view relative) {
	const std::string lower = Lower(relative);
	const size_t slash = lower.find('/');
	const std::string first = slash == std::string::npos ? lower : lower.substr(0, slash);
	return first == "memstick" || first == "installed.txt" || first == "portable.txt" || first == "update-backup";
}

inline bool IsAppExecutable(std::string_view relative) {
	const std::string lower = Lower(relative);
	return lower.find('/') == std::string::npos && EndsWith(lower, ".exe") && lower.compare(0, 17, "rollbackpsptekken") == 0;
}

// Release notes are Markdown; show them as plain text.
inline std::string NotesToPlainText(std::string_view markdown) {
	std::string out;
	size_t start = 0;
	while (start <= markdown.size()) {
		size_t end = markdown.find('\n', start);
		if (end == std::string_view::npos) end = markdown.size();
		std::string line(markdown.substr(start, end - start));
		start = end + 1;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		size_t i = 0;
		while (i < line.size() && line[i] == '#') ++i;
		if (i > 0 && i < line.size() && line[i] == ' ') line = line.substr(i + 1);
		size_t indent = 0;
		while (indent < line.size() && line[indent] == ' ') ++indent;
		if (indent + 1 < line.size() && (line[indent] == '-' || line[indent] == '*') && line[indent + 1] == ' ')
			line = line.substr(0, indent) + "- " + line.substr(indent + 2);
		std::string clean;
		for (size_t k = 0; k < line.size(); ++k) {
			if ((line[k] == '*' || line[k] == '_') && k + 1 < line.size() && line[k + 1] == line[k]) {
				++k;
				continue;
			}
			if (line[k] == '`') continue;
			clean.push_back(line[k]);
		}
		out += clean;
		if (end < markdown.size()) out.push_back('\n');
		if (end >= markdown.size()) break;
	}
	while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
	return out;
}

inline std::string HexDigest(const uint8_t digest[32]) {
	static const char *digits = "0123456789abcdef";
	std::string out;
	for (int i = 0; i < 32; ++i) {
		out.push_back(digits[digest[i] >> 4]);
		out.push_back(digits[digest[i] & 15]);
	}
	return out;
}

}  // namespace RollbackUpdate
