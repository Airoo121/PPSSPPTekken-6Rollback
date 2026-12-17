// Copyright (c) 2026- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

#include "ppsspp_config.h"

#include <algorithm>
#include <ctime>
#include <regex>

#include <zlib.h>

#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Common/Net/URL.h"
#include "Common/StringUtils.h"
#include "Common/System/System.h"
#include "Core/Config.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/RollbackReport.h"
#include "Core/System.h"
#include "Common/CPUDetect.h"
#include "Common/CommonWindows.h"
#if PPSSPP_PLATFORM(ANDROID)
#include <sys/system_properties.h>
#endif
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(LINUX)
#include <unistd.h>
#endif

namespace RollbackReport {

namespace {

constexpr size_t MAX_MATCH_REPORTS = 12;
constexpr size_t LOG_TAIL_BYTES = 1024 * 1024;

const char *PlatformName() {
#if PPSSPP_PLATFORM(ANDROID)
	return "Android";
#elif PPSSPP_PLATFORM(WINDOWS)
	return "Windows";
#else
	return "Other";
#endif
}

void Put16(std::string &out, uint32_t v) {
	out.push_back((char)(v & 0xFF));
	out.push_back((char)((v >> 8) & 0xFF));
}

void Put32(std::string &out, uint32_t v) {
	Put16(out, v & 0xFFFF);
	Put16(out, v >> 16);
}

// Raw deflate (no zlib header), as stored in .zip entries. Empty on failure.
bool Deflate(const std::string &in, std::string *out) {
	z_stream zs{};
	if (deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		return false;
	out->resize(deflateBound(&zs, (uLong)in.size()));
	zs.next_in = (Bytef *)in.data();
	zs.avail_in = (uInt)in.size();
	zs.next_out = (Bytef *)&(*out)[0];
	zs.avail_out = (uInt)out->size();
	const int result = deflate(&zs, Z_FINISH);
	out->resize(zs.total_out);
	deflateEnd(&zs);
	return result == Z_STREAM_END;
}

}  // namespace

std::string Sanitize(std::string_view text) {
	// "continuousPeerIP": 1235537008 and the like: the field stays, the address does not.
	static const std::regex ipField(R"re(("[A-Za-z_]*(?:IP|Ip)"\s*:\s*)(-?\d+|"[^"]*"))re");
	// Dotted IPv4, but not inside a version such as v1.0.6.1 or a longer number.
	static const std::regex ipv4(R"re((^|[^\w.])\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}(?![\w.]))re");
	static const std::regex mac(R"re(\b[0-9A-Fa-f]{2}([:-])[0-9A-Fa-f]{2}(?:\1[0-9A-Fa-f]{2}){4}\b)re");
	static const std::regex userPath(R"re(([A-Za-z]:(?:\\\\|[\\/])+Users(?:\\\\|[\\/])+)[^\\/"\r\n]+)re", std::regex::icase);
	// Player names (PSP nicknames) in ad hoc server and peer log lines.
	static const std::regex serverName(R"re((AdhocServer: |\bfrom )(?!Invalid Opcode)[^()\r\n]*?( \(MAC: ))re");
	static const std::regex peerName(R"re((\[xx:xx:xx:xx:xx:xx\]\[[^\]]*\]\[)[^\]]*)re");
	static const std::regex tagName(R"re(\[(PlayerName|PeerName|name)([:=])[^\]]*)re");
	static const std::regex listName(R"re((PeerNameList \[)[^\]:]*)re");
	static const std::regex chat(R"re(chat message|send chat|would have sent|\) sent ")re", std::regex::icase);

	std::string out;
	out.reserve(text.size());
	size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		const bool newline = end != std::string_view::npos;
		if (!newline)
			end = text.size();
		std::string line(text.substr(pos, end - pos));
		// Match reports are megabytes of numbers; cheap checks keep the regexes
		// to the few lines that can contain something to remove.
		auto has = [&line](const char *s) { return line.find(s) != std::string::npos; };
		auto count = [&line](char c) { return std::count(line.begin(), line.end(), c); };
		if ((has("hat") || has("HAT") || has("sent") || has("SENT") || has("ould have")) && std::regex_search(line, chat)) {
			line = "[chat message removed]";
		} else {
			if (has("IP\"") || has("Ip\""))
				line = std::regex_replace(line, ipField, "$1\"\"");
			if (count('.') >= 3)
				line = std::regex_replace(line, ipv4, "$1x.x.x.x");
			if (count(':') >= 5 || count('-') >= 5)
				line = std::regex_replace(line, mac, "xx:xx:xx:xx:xx:xx");
			if (has("sers") || has("SERS"))
				line = std::regex_replace(line, userPath, "$1<user>");
			if (has(" (MAC: "))
				line = std::regex_replace(line, serverName, "$1<player>$2");
			if (has("[xx:xx:xx:xx:xx:xx]["))
				line = std::regex_replace(line, peerName, "$1<player>");
			if (has("ame:") || has("ame="))
				line = std::regex_replace(line, tagName, "[$1$2<player>");
			if (has("PeerNameList ["))
				line = std::regex_replace(line, listName, "$1<player>");
		}
		out += line;
		if (newline)
			out.push_back('\n');
		pos = end + 1;
	}
	return out;
}

std::vector<uint8_t> MakeZip(const std::vector<std::pair<std::string, std::string>> &files, uint16_t dosDate, uint16_t dosTime) {
	std::string zip, central;
	uint16_t count = 0;
	for (const auto &[name, data] : files) {
		std::string packed;
		uint16_t method = 8;
		if (!Deflate(data, &packed) || packed.size() >= data.size()) {
			packed = data;  // Stored when deflate does not help (or fails).
			method = 0;
		}
		const uint32_t crc = (uint32_t)crc32(0, (const Bytef *)data.data(), (uInt)data.size());
		const uint32_t offset = (uint32_t)zip.size();
		const uint16_t flags = 0x0800;  // UTF-8 names
		Put32(zip, 0x04034b50);
		Put16(zip, 20); Put16(zip, flags); Put16(zip, method); Put16(zip, dosTime); Put16(zip, dosDate);
		Put32(zip, crc); Put32(zip, (uint32_t)packed.size()); Put32(zip, (uint32_t)data.size());
		Put16(zip, (uint32_t)name.size()); Put16(zip, 0);
		zip += name;
		zip += packed;

		Put32(central, 0x02014b50);
		Put16(central, 20); Put16(central, 20); Put16(central, flags); Put16(central, method);
		Put16(central, dosTime); Put16(central, dosDate);
		Put32(central, crc); Put32(central, (uint32_t)packed.size()); Put32(central, (uint32_t)data.size());
		Put16(central, (uint32_t)name.size()); Put16(central, 0); Put16(central, 0);
		Put16(central, 0); Put16(central, 0); Put32(central, 0); Put32(central, offset);
		central += name;
		count++;
	}
	const uint32_t centralOffset = (uint32_t)zip.size();
	zip += central;
	Put32(zip, 0x06054b50);
	Put16(zip, 0); Put16(zip, 0); Put16(zip, count); Put16(zip, count);
	Put32(zip, (uint32_t)central.size()); Put32(zip, centralOffset); Put16(zip, 0);
	return std::vector<uint8_t>(zip.begin(), zip.end());
}

std::string SystemProperty(const char *name) {
#if PPSSPP_PLATFORM(ANDROID)
	char value[PROP_VALUE_MAX] = {};
	__system_property_get(name, value);
	return value;
#else
	(void)name;
	return "";
#endif
}

double TotalRamMiB() {
#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	MEMORYSTATUSEX st{};
	st.dwLength = sizeof(st);
	return GlobalMemoryStatusEx(&st) ? (double)st.ullTotalPhys / (1024.0 * 1024.0) : -1.0;
#elif PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(LINUX)
	const long pages = sysconf(_SC_PHYS_PAGES), pageSize = sysconf(_SC_PAGESIZE);
	return pages > 0 && pageSize > 0 ? (double)pages * (double)pageSize / (1024.0 * 1024.0) : -1.0;
#else
	return -1.0;
#endif
}

std::string DeviceSummary() {
	const std::string soc = SystemProperty("ro.soc.model"), board = SystemProperty("ro.board.platform");
	return StringFromFormat(
		"System version: %d\n"
		"Chip: %s\n"
		"CPU cores: %d\n"
		"RAM: %.0f MiB\n"
		"GPU backend: %d%s\n"
		"Display refresh: %.1f Hz\n"
		"Saved settings: frameskip %d, auto frameskip %s, skip buffer effects %s\n",
		System_GetPropertyInt(SYSPROP_SYSTEMVERSION),
		soc.empty() && board.empty() ? "unknown" : (soc + (board.empty() ? "" : " (" + board + ")")).c_str(),
		cpu_info.num_cores, TotalRamMiB(), g_Config.iGPUBackend, g_Config.bSoftwareRendering ? " (software rendering)" : "",
		System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE),
		g_Config.iFrameSkip, g_Config.bAutoFrameSkip ? "on" : "off", g_Config.bSkipBufferEffects ? "on" : "off");
}

Result Create() {
	Result result;
	const Path system = GetSysDirectory(DIRECTORY_SYSTEM);
	std::vector<std::pair<std::string, std::string>> files;
	auto add = [&](const Path &path, const std::string &name, size_t tailBytes) {
		std::string text;
		if (!File::Exists(path) || !File::ReadBinaryFileToString(path, &text))
			return;
		if (tailBytes && text.size() > tailBytes) {
			text.erase(0, text.size() - tailBytes);
			const size_t newline = text.find('\n');
			if (newline != std::string::npos)
				text.erase(0, newline + 1);
		}
		files.emplace_back(name, Sanitize(text));
		result.logFiles++;
	};

	std::vector<File::FileInfo> listing;
	File::GetFilesInDir(system, &listing, "json");
	std::vector<File::FileInfo> matches;
	for (const File::FileInfo &info : listing) {
		if (!info.isDirectory && startsWith(info.name, "tekken6-rollback-auto-") && info.name.find("first-stall") == std::string::npos)
			matches.push_back(info);
	}
	std::sort(matches.begin(), matches.end(), [](const File::FileInfo &a, const File::FileInfo &b) { return a.mtime > b.mtime; });
	if (matches.size() > MAX_MATCH_REPORTS)
		matches.resize(MAX_MATCH_REPORTS);
	for (const File::FileInfo &info : matches)
		add(system / info.name, "match-reports/" + info.name, 0);
	add(system / "tekken6-relay-lobby.json", "tekken6-relay-lobby.json", 0);
	add(system / "latency-stats.json", "latency-stats.json", 0);
	add(GetSysDirectory(DIRECTORY_DUMP) / "log.txt", "log.txt", LOG_TAIL_BYTES);

	const time_t now = time(nullptr);
	const tm local = *localtime(&now);
	char stamp[32];
	strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
	char readable[32];
	strftime(readable, sizeof(readable), "%Y-%m-%d %H:%M:%S", &local);
	std::string info = StringFromFormat(
		"%s %s problem report\n"
		"Created: %s\n"
		"Platform: %s\n"
		"Device: %s\n"
		"Log files included: %d\n"
		"%s"
		"\n"
		"IP addresses, MAC addresses, player names, the Windows user name in paths and chat messages were removed.\n"
		"No saves, save states, settings or game files are included.\n",
		ROLLBACK_APP_NAME, ROLLBACK_APP_VERSION, readable, PlatformName(), System_GetProperty(SYSPROP_NAME).c_str(), result.logFiles,
		DeviceSummary().c_str());
	files.insert(files.begin(), {"info.txt", info});

	const uint16_t dosDate = (uint16_t)(((local.tm_year - 80) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday);
	const uint16_t dosTime = (uint16_t)((local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2));
	const std::vector<uint8_t> zip = MakeZip(files, dosDate, dosTime);

#if PPSSPP_PLATFORM(ANDROID)
	const Path folder = g_Config.appCacheDirectory / "report";
#else
	const Path folder = system / "REPORTS";
#endif
	File::CreateFullPath(folder);
	result.fileName = std::string("RollbackPSPTekken-report-") + stamp + ".zip";
	result.zip = folder / result.fileName;
	if (!File::WriteDataToFile(false, zip.data(), zip.size(), result.zip)) {
		result.error = "Couldn't write " + result.zip.ToVisualString();
		return result;
	}
	result.ok = true;
	return result;
}

std::string IssueUrl(const std::string &reportName) {
	const std::string title = StringFromFormat("Problem report (%s, %s)", ROLLBACK_APP_VERSION, PlatformName());
	const std::string body = StringFromFormat(
		"**Version:** %s\n**Platform:** %s\n**Device:** %s\n\n"
		"**What happened?**\n\n\n"
		"**When? (menu, lobby, round 1, after a rematch...)**\n\n\n"
		"**Report file:** drag `%s` into this box (PC: it is in the folder that just opened; "
		"Android: Download/RollbackPSPTekken).\n",
		ROLLBACK_APP_VERSION, PlatformName(), System_GetProperty(SYSPROP_NAME).c_str(), reportName.c_str());
	return std::string(NEW_ISSUE_URL) + "?title=" + UriEncode(title) + "&body=" + UriEncode(body);
}

}  // namespace RollbackReport
