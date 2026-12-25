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
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <regex>

#include <zlib.h>

#include "Common/Data/Format/JSONReader.h"
#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Common/Net/URL.h"
#include "Common/StringUtils.h"
#include "Common/System/System.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/RollbackReport.h"
#include "Core/System.h"
#include "Core/Tekken6RollbackGame.h"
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

constexpr size_t MAX_MATCH_REPORTS = 20;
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

bool IsWordChar(char c) {
	return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80;
}

// Replaces word (any case) where it is not part of a longer word.
void RemoveWord(std::string &text, const std::string &word) {
	auto same = [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); };
	std::string out;
	size_t copied = 0;
	auto from = text.begin();
	while (true) {
		const auto hit = std::search(from, text.end(), word.begin(), word.end(), same);
		if (hit == text.end())
			break;
		const size_t at = hit - text.begin(), end = at + word.size();
		if ((at > 0 && IsWordChar(text[at - 1]) && IsWordChar(word.front())) ||
			(end < text.size() && IsWordChar(text[end]) && IsWordChar(word.back()))) {
			from = hit + 1;
			continue;
		}
		out.append(text, copied, at - copied);
		out += "<private>";
		copied = end;
		from = text.begin() + end;
	}
	if (copied) {
		out.append(text, copied, std::string::npos);
		text = std::move(out);
	}
}

// "a,b;c,d;" with the column names "x,y": the values of one column.
std::vector<double> TableColumn(const json::JsonGet &report, const char *table, const char *columns, std::string_view column) {
	std::vector<double> values;
	std::vector<std::string_view> names, rows, cells;
	SplitString(report.getStringOr(columns, ""), ',', names);
	const size_t index = std::find(names.begin(), names.end(), column) - names.begin();
	if (index == names.size())
		return values;
	SplitString(report.getStringOr(table, ""), ';', rows);
	for (std::string_view row : rows) {
		cells.clear();
		SplitString(row, ',', cells);
		if (cells.size() == names.size())
			values.push_back(atof(std::string(cells[index]).c_str()));
	}
	return values;
}

// The rating the match itself used (Tekken6Rollback::DevicePerfTier), in words.
const char *DeviceSpeed(const json::JsonGet &report, const char *valid, const char *tier) {
	if (!report.getBoolOr(valid, false))
		return "not measured";
	switch (report.getInt(tier, 0)) {
	case 0: return "FAST";
	case 1: return "BORDERLINE";
	default: return "SLOW";
	}
}

// Android's thermal status (0 cool ... 2 moderate, 3 severe), the hottest of the match; 0 where unknown.
int HottestThermalStatus(const json::JsonGet &report) {
	std::vector<std::string_view> names;
	SplitString(report.getStringOr("fastCoresColumns", ""), ',', names);
	const size_t index = std::find(names.begin(), names.end(), "hottestThermalStatus") - names.begin();
	const JsonNode *values = report.getArray("fastCores");
	const JsonNode *value = values ? values->value.toNode() : nullptr;
	for (size_t i = 0; value && i < index; ++i)
		value = value->next;
	return value && value->value.getTag() == JSON_NUMBER ? (int)value->value.toNumber() : 0;
}

const char *OnOff(bool on) { return on ? "on" : "off"; }

// The kind of ad hoc server only: a private server's name or address can point to a person.
const char *ServerKind() {
	const std::string &server = g_Config.sProAdhocServer;
	if (g_Config.bEnableAdhocServer && (server == "localhost" || server == "127.0.0.1"))
		return "built in, on this device";
	const bool address = server.find(':') != std::string::npos || server.find_first_not_of("0123456789.") == std::string::npos;
	return server.empty() ? "none" : address ? "by address (hidden)" : "by name (hidden)";
}

}  // namespace

std::vector<std::string> PrivateWords() {
	std::vector<std::string> words;
	auto add = [&](std::string word) {
		// Too short, or a default every player has: nothing private, and it would garble the logs.
		if (word.size() < 3 || word == "PPSSPP" || word == "localhost" || word == "127.0.0.1")
			return;
		words.push_back(std::move(word));
	};
	add(g_Config.sNickName);
	add(g_Config.sProAdhocServer);
	add(g_Config.sInfrastructureUsername);
	add(g_Config.sAchievementsUserName);
	add(g_Config.sMACAddress);
	add(ReplaceAll(g_Config.sMACAddress, ":", ""));
#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	for (const char *name : { "USERNAME", "COMPUTERNAME" }) {
		if (const char *value = getenv(name))
			add(value);
	}
#endif
	// Longest first, so a name inside another one doesn't leave a piece behind.
	std::sort(words.begin(), words.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
	return words;
}

std::string RollbackLogLines(std::string_view log) {
	std::vector<std::string_view> lines;
	SplitString(log, '\n', lines);
	std::string out;
	for (std::string_view line : lines) {
		for (const char *word : { "Tekken6", "ollback", "GGPO", "relay", "Relay" }) {
			if (line.find(word) != std::string_view::npos) {
				out.append(line);
				out.push_back('\n');
				break;
			}
		}
	}
	return out;
}

std::string MatchSummary(const std::string &when, const std::string &matchReportJson) {
	json::JsonReader reader(matchReportJson.data(), matchReportJson.size());
	const json::JsonGet g = reader.root();
	if (!reader.ok() || !g)
		return when + "  (this match report could not be read)\n";
	const std::string error = g.getStringOr("error", "");
	const int frames = g.getInt("continuousFrame", 0);
	if (frames <= 0) {
		return when + "  no rollback match here, state: " + g.getStringOr("phase", "unknown") +
			(error.empty() ? "" : "\n    ! error: " + error) + "\n";
	}

	// Speed, without the first and last seconds of the round.
	const std::vector<double> live = TableColumn(g, "spikeTimeline", "spikeTimelineColumns", "liveFrames");
	std::vector<double> played;
	for (double value : live) {
		if (value > 0.0)
			played.push_back(value);
	}
	if (played.size() > 3)
		played = std::vector<double>(played.begin() + 1, played.end() - 2);
	double fps = 0.0;
	for (double value : played)
		fps += value / (double)played.size();

	int deepest = 0;
	for (double value : TableColumn(g, "spikeTimeline", "spikeTimelineColumns", "maxDepth"))
		deepest = std::max(deepest, (int)value);

	// Stops: the match waits for inputs. The side says whose.
	const std::vector<double> stops = TableColumn(g, "freezeWaits", "freezeWaitsColumns", "durationMs");
	const std::vector<double> sides = TableColumn(g, "freezeWaits", "freezeWaitsColumns", "side");
	double stopped = 0.0, longest = 0.0;
	int bySide[4] = {};
	for (size_t i = 0; i < stops.size(); ++i) {
		stopped += stops[i];
		longest = std::max(longest, stops[i]);
		const int side = i < sides.size() ? (int)sides[i] : 0;
		++bySide[side >= 1 && side <= 3 ? side : 0];
	}

	const double workMs = g.getFloat("localPerfP90WorkMs", 0.0);
	const int revives = g.getInt("relayPdpRevives", 0);
	const int peerProfile = g.getInt("peerRollbackProfile", -1);
	std::string out = when + StringFromFormat("  %d frames, %.1f fps, ping %.0f ms (jitter %.0f), delay %dF, %d rollbacks (deepest %dF)\n",
		frames, fps, g.getFloat("netRttSmoothedMs", 0.0), g.getFloat("netJitterMs", 0.0), g.getInt("addedInputDelayFrames", 0),
		g.getInt("ggpoCorrections", 0), deepest);
	out += StringFromFormat("    app %s, profile %s, opponent %s\n", g.getStringOr("appVersion", "?"), g.getStringOr("rollbackProfile", "?"),
		peerProfile < 0 ? "unknown" : Tekken6Rollback::RollbackProfileName(Tekken6Rollback::ToRollbackProfile(peerProfile)));
	out += StringFromFormat("    this device: %s (needs %.1f ms per frame, 16.7 is the limit), opponent's device: %s\n",
		DeviceSpeed(g, "localPerfValid", "localPerfTier"), workMs, DeviceSpeed(g, "peerPerfValid", "peerPerfTier"));
	if (!stops.empty()) {
		out += StringFromFormat("    ! stops: %d, %.1f s in total, longest %.0f ms: this device %d, this device's connection %d, other side or server %d, unknown %d\n",
			(int)stops.size(), stopped / 1000.0, longest, bySide[1], bySide[2], bySide[3], bySide[0]);
	}
	if (g.getBoolOr("localPerfValid", false) && g.getInt("localPerfTier", 0) >= 2)
		out += "    ! this device is too slow for a steady 60 fps\n";
	if (g.getBoolOr("peerPerfValid", false) && g.getInt("peerPerfTier", 0) >= 2)
		out += "    ! the opponent's device is too slow for a steady 60 fps\n";
	if (HottestThermalStatus(g) >= 2)
		out += "    ! this phone got hot, which makes it slower\n";
	if (revives > 0)
		out += StringFromFormat("    ! the connection to the server was rebuilt, times: %d\n", revives);
	if (!error.empty())
		out += "    ! error: " + error + "\n";
	return out;
}

std::string Sanitize(std::string_view text, const std::vector<std::string> &privateWords) {
	// "continuousPeerIP": 1235537008 and the like: the field stays, the address does not.
	static const std::regex ipField(R"re(("[A-Za-z_]*(?:IP|Ip)"\s*:\s*)(-?\d+|"[^"]*"))re");
	// Dotted IPv4, but not inside a version such as v1.0.6.1 or a longer number.
	static const std::regex ipv4(R"re((^|[^\w.])\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}(?![\w.]))re");
	static const std::regex mac(R"re(\b[0-9A-Fa-f]{2}([:-])[0-9A-Fa-f]{2}(?:\1[0-9A-Fa-f]{2}){4}\b)re");
	static const std::regex ipv6(R"re((^|[^\w:.])(?:(?:[0-9A-Fa-f]{1,4}:){7}[0-9A-Fa-f]{1,4}|(?:[0-9A-Fa-f]{1,4}:){1,6}(?::[0-9A-Fa-f]{1,4}){1,6}|(?:[0-9A-Fa-f]{1,4}:){1,7}:|::(?:[0-9A-Fa-f]{1,4}:){0,6}[0-9A-Fa-f]{1,4})(?![\w:]))re");
	static const std::regex email(R"re([\w.+-]+@[\w-]+(?:\.[\w-]+)+)re");
	// Raw bytes of a packet the game did not expect: nobody can tell what is in them.
	static const std::regex packetHex(R"re(("[A-Za-z]*Hex"\s*:\s*)"[^"]*")re");
	static const std::regex userPath(R"re(((?:[A-Za-z]:(?:\\\\|[\\/])+Users|/home|/Users)(?:\\\\|[\\/])+)[^\\/"\r\n]+)re", std::regex::icase);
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
			if (has("::") || count(':') >= 7)
				line = std::regex_replace(line, ipv6, "$1<ipv6>");
			if (has("@"))
				line = std::regex_replace(line, email, "<email>");
			if (has("Hex\""))
				line = std::regex_replace(line, packetHex, "$1\"\"");
			if (has("sers") || has("SERS") || has("/home"))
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
	for (const std::string &word : privateWords)
		RemoveWord(out, word);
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
		"Saved settings: frameskip %d, auto frameskip %s, skip buffer effects %s\n"
		"Rollback: %s, profile %s, direct UDP %s, relay over UDP %s\n"
		"Server: %s\n"
		"Enhanced features: %s\n"
		"Sound: %s, volume of the game %d\n",
		System_GetPropertyInt(SYSPROP_SYSTEMVERSION),
		soc.empty() && board.empty() ? "unknown" : (soc + (board.empty() ? "" : " (" + board + ")")).c_str(),
		cpu_info.num_cores, TotalRamMiB(), g_Config.iGPUBackend, g_Config.bSoftwareRendering ? " (software rendering)" : "",
		System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE),
		g_Config.iFrameSkip, g_Config.bAutoFrameSkip ? "on" : "off", g_Config.bSkipBufferEffects ? "on" : "off",
		g_Config.bEnableTekken6Rollback ? "on" : "OFF (matches are played without rollback)",
		Tekken6Rollback::RollbackProfileName(Tekken6Rollback::ToRollbackProfile(g_Config.iRollbackProfile)),
		OnOff(g_Config.iRollbackTransport == 0), OnOff(g_Config.bAdhocUseUdp), ServerKind(), OnOff(g_Config.bEnableTekken6Mods),
		g_Config.iAudioPlaybackMode == (int)AudioSyncMode::GRANULAR ? "granular" : "classic", g_Config.iGameVolume);
}

Result Create() {
	Result result;
	const Path system = GetSysDirectory(DIRECTORY_SYSTEM);
	const std::vector<std::string> privateWords = PrivateWords();
	// Match reports are numbers with fixed names: a nickname like "2024" must not cut into them.
	std::vector<std::string> jsonWords;
	std::copy_if(privateWords.begin(), privateWords.end(), std::back_inserter(jsonWords),
		[](const std::string &word) { return word.find_first_not_of("0123456789") != std::string::npos; });
	std::vector<std::pair<std::string, std::string>> files;
	std::string summary;
	auto add = [&](const Path &path, const std::string &name, size_t tailBytes, const std::string &matchTime = "") {
		std::string text;
		if (!File::Exists(path) || !File::ReadBinaryFileToString(path, &text))
			return;
		if (!matchTime.empty())
			summary += MatchSummary(matchTime, text) + "    file: " + name + "\n\n";
		if (tailBytes && text.size() > tailBytes) {
			text.erase(0, text.size() - tailBytes);
			const size_t newline = text.find('\n');
			if (newline != std::string::npos)
				text.erase(0, newline + 1);
		}
		if (name == "log.txt") {
			text = RollbackLogLines(text);
			if (text.empty())
				return;
		}
		files.emplace_back(name, Sanitize(text, endsWith(name, ".json") ? jsonWords : privateWords));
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
	for (const File::FileInfo &info : matches) {
		// The .zip gives every file the same time, so the summary says when each match was.
		const time_t written = (time_t)info.mtime;
		char when[32];
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&written));
		add(system / info.name, "match-reports/" + info.name, 0, when);
	}
	add(system / "tekken6-relay-lobby.json", "tekken6-relay-lobby.json", 0);
	add(system / "latency-stats.json", "latency-stats.json", 0);
	add(GetSysDirectory(DIRECTORY_DUMP) / "log.txt", "log.txt", LOG_TAIL_BYTES);

	const time_t now = time(nullptr);
	const tm local = *localtime(&now);
	char stamp[32];
	strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
	char readable[32];
	strftime(readable, sizeof(readable), "%Y-%m-%d %H:%M:%S", &local);
	// To line up this report with the opponent's, who may live in another time zone.
	char utc[16];
	strftime(utc, sizeof(utc), "%H:%M", gmtime(&now));
	std::string info = StringFromFormat(
		"%s %s problem report\n"
		"Created: %s (%s UTC)\n"
		"Platform: %s\n"
		"Device: %s\n"
		"Log files included: %d\n"
		"%s"
		"\n"
		"summary.txt lists the matches, newest first; lines with ! are what stands out.\n"
		"\n"
		"IP addresses, server names, MAC addresses, email addresses, player names, user and computer names and chat were removed.\n"
		"No saves, save states, settings files or game files are included.\n",
		ROLLBACK_APP_NAME, ROLLBACK_APP_VERSION, readable, utc, PlatformName(), System_GetProperty(SYSPROP_NAME).c_str(), result.logFiles,
		DeviceSummary().c_str());
	if (!g_Config.bEnableTekken6Rollback)
		summary.insert(0, "! Rollback is switched OFF on this device.\n\n");
	if (matches.empty())
		summary += "No online matches found.\n";
	files.insert(files.begin(), {"summary.txt", Sanitize(summary, privateWords)});
	files.insert(files.begin(), {"info.txt", Sanitize(info, privateWords)});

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
		"**When? (time, and: menu, lobby, round 1, after a rematch...)**\n\n\n"
		"**Wi-Fi, mobile data or cable? And your opponent, if you know?**\n\n\n"
		"**Did your opponent see it too? Their report helps a lot, both sides together show the cause.**\n\n\n"
		"**Report file:** drag `%s` into this box (PC: it is in the folder that just opened; "
		"Android: Download/RollbackPSPTekken).\n",
		ROLLBACK_APP_VERSION, PlatformName(), System_GetProperty(SYSPROP_NAME).c_str(), reportName.c_str());
	return std::string(NEW_ISSUE_URL) + "?title=" + UriEncode(title) + "&body=" + UriEncode(body);
}

}  // namespace RollbackReport
