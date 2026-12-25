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

#pragma once

// "Report a Problem" (v1.0.6.2): packs the newest rollback match reports and
// logs into one .zip for a GitHub issue, with what could identify players removed.

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Common/File/Path.h"

namespace RollbackReport {

constexpr const char *NEW_ISSUE_URL = "https://github.com/Airoo121/PPSSPPTekken-6Rollback/issues/new";
// Device details shared by match reports and info.txt.
std::string SystemProperty(const char *name);  // Android system property, else empty
double TotalRamMiB();  // -1 when unknown
std::string DeviceSummary();  // several lines of device/settings details

// Where players send report .zip files by email.
constexpr const char *REPORT_EMAIL = "mlogen2@gmail.com";

// Removes IP addresses (v4, v6 and the numeric IP fields of match reports), MAC
// addresses, email addresses, raw packet bytes, player names, the user name in
// paths and chat lines. privateWords are removed wherever they stand as a word.
std::string Sanitize(std::string_view text, const std::vector<std::string> &privateWords = {});

// This player's own nickname, server, MAC address, account and computer names.
std::vector<std::string> PrivateWords();

// Only the rollback and relay lines of a log.txt: the rest (file paths, friends,
// other games) is not needed for a problem report.
std::string RollbackLogLines(std::string_view log);

// A few readable lines about one match report: speed, ping, rollbacks, where each
// stop came from, and what stands out. Built only from numbers and fixed names.
std::string MatchSummary(const std::string &when, const std::string &matchReportJson);

// A .zip (deflate) of the given name/content pairs, built in memory.
// dosDate/dosTime are the MS-DOS date and time stored for every entry.
std::vector<uint8_t> MakeZip(const std::vector<std::pair<std::string, std::string>> &files, uint16_t dosDate, uint16_t dosTime);

struct Result {
	bool ok = false;
	Path zip;              // The written report.
	std::string fileName;  // Its file name.
	int logFiles = 0;      // Logs found and included (info.txt not counted).
	std::string error;
};

// Writes the report: PC to memstick/PSP/SYSTEM/REPORTS, Android to the app
// cache (System_PublishReportFile then copies it to Download/RollbackPSPTekken).
Result Create();

// GitHub "new issue" page with the version, platform and report name filled in.
std::string IssueUrl(const std::string &reportName);

}  // namespace RollbackReport
