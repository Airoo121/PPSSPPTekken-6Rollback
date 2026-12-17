#include "Core/Tekken6Mods.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>

#include "Common/Crypto/sha256.h"
#include "Common/Data/Encoding/Compression.h"
#include "Common/File/VFS/VFS.h"

namespace Tekken6Mods {

namespace {

constexpr size_t HEADER_BYTES = 84;  // "T6MD", version, base size+sha, target size+sha, zlib size

uint32_t Read32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

std::array<uint8_t, 32> Sha256(const uint8_t *data, size_t size) {
	std::array<uint8_t, 32> digest{};
	sha256_context ctx;
	sha256_starts(&ctx);
	sha256_update(&ctx, data, (uint32_t)size);
	sha256_finish(&ctx, digest.data());
	return digest;
}

std::array<uint8_t, 32> g_bootDigest{};
uint32_t g_activeFeatures = 0;

std::mutex g_noticeLock;  // set on the emu thread, taken on the UI thread
bool g_noticePending = false;
bool g_noticeInstalled = false;
std::string g_noticeReason;

// Shown to players as is, so plain words only.
constexpr char NOT_ORIGINAL[] = "This copy of Tekken 6 isn't the original USA game. Use the original Tekken 6 USA game.";
constexpr char MERGED[] = "This Tekken 6 was already modded. All its own features were kept, and RollbackPSPTekken added the features it was missing.";
constexpr char DAMAGED[] = "A RollbackPSPTekken file is damaged. Reinstall the app.";

}  // namespace

const char KEPT_AS_IS[] = "This Tekken 6 already has its own lobby, rank or stage mods, so it was kept exactly as it is (all its features stay).";

// Applies "u32 count, runs of (u32 offset, u32 length, bytes)" to `buffer`.
static bool ApplyRuns(const std::string &body, uint8_t *buffer, size_t size) {
	if (body.size() < 4) return false;
	const uint8_t *p = (const uint8_t *)body.data();
	const size_t end = body.size();
	const uint32_t count = Read32(p);
	size_t at = 4;
	for (uint32_t i = 0; i < count; ++i) {
		if (end - at < 8) return false;
		const uint32_t offset = Read32(p + at), length = Read32(p + at + 4);
		at += 8;
		if (length > end - at || offset > size || length > size - offset) return false;
		memcpy(buffer + offset, p + at, length);
		at += length;
	}
	return at == end;
}

struct Run { uint32_t offset, length; const uint8_t *data; };
static bool ParseRuns(const std::string &body, std::vector<Run> *runs) {
	if (body.size() < 4) return false;
	const uint8_t *p = (const uint8_t *)body.data();
	const size_t end = body.size();
	const uint32_t count = Read32(p);
	size_t at = 4;
	for (uint32_t i = 0; i < count; ++i) {
		if (end - at < 8) return false;
		const uint32_t offset = Read32(p + at), length = Read32(p + at + 4);
		at += 8;
		if (length > end - at) return false;
		runs->push_back({offset, length, p + at});
		at += length;
	}
	return at == end;
}

// Update 72 (2026-11-23, user: "the iso should not remove or hide the other
// features"): an already modded executable keeps everything it has. Each change
// of this mod is added only where the executable still holds the original game
// code (known from the restore section) or, past the original, empty space; a
// change already present is skipped. Anything else means the ISO has its own
// version of these features: then nothing is added and it runs exactly as is.
// The PSP load size (ELF program header, file offsets 68..75) becomes the larger
// of the two. Returns false with KEPT_AS_IS on any conflict.
// Update 73 (2026-11-24, user: "TPPSSPP6 [DX Tech Android]" has no lobby or rank
// but was kept as is): decided per hook spot, word by word. A spot where the ISO
// has its own code (e.g. DX Tech's own stage select at 08933C84, where this mod's
// all-stages hook also sits) keeps the ISO's version and that one change is
// skipped; every other spot gets this mod. Bytes past the ISO's loaded ELF
// segment (DX Tech carries 336 unloaded bytes after the original end) count as
// empty. More than MAX_KEPT_SPOTS clashes, or the ISO's own loaded code where
// this mod's code goes, means it has its own versions of these features: kept as is.
static constexpr int MAX_KEPT_SPOTS = 3;
static constexpr uint32_t NEIGHBOR_BYTES = 32;
static int g_lastKeptSpots = 0;
enum class MergeResult { Merged, Conflict, Damaged };
static MergeResult MergeIntoModded(const std::vector<Run> &runs, const std::vector<Run> &original, uint32_t expectedBase,
	uint32_t targetSize, const uint8_t *exe, size_t exeSize, std::vector<uint8_t> *out) {
	g_lastKeptSpots = 0;
	// End of what the PSP loads from the ISO's executable (first program header).
	size_t loadedEnd = exeSize;
	if (exeSize >= 52 + 32 && memcmp(exe, "\x7f" "ELF", 4) == 0) {
		const uint64_t end = (uint64_t)Read32(exe + 52 + 4) + Read32(exe + 52 + 16);
		if (end <= exeSize) loadedEnd = (size_t)end;
	}
	auto originalAt = [&](uint32_t offset, uint32_t length) -> const uint8_t * {
		for (const Run &r : original)
			if (offset >= r.offset && length <= r.length && offset - r.offset <= r.length - length) return r.data + (offset - r.offset);
		return nullptr;
	};
	constexpr uint32_t HEADER_LO = 68, HEADER_HI = 76;
	const size_t size = std::max<size_t>(exeSize, targetSize);
	if (size > 24 * 1024 * 1024) return MergeResult::Damaged;
	out->assign(exe, exe + exeSize);
	out->resize(size, 0);
	uint8_t header[HEADER_HI - HEADER_LO];
	const uint8_t *headerOriginal = originalAt(HEADER_LO, HEADER_HI - HEADER_LO);
	if (!headerOriginal) return MergeResult::Damaged;
	memcpy(header, headerOriginal, sizeof(header));
	for (const Run &r : runs) {
		if ((size_t)r.offset + r.length > targetSize) return MergeResult::Damaged;
		if (r.offset >= HEADER_LO && r.offset + r.length <= HEADER_HI) {
			memcpy(header + (r.offset - HEADER_LO), r.data, r.length);  // the mod's load size
			continue;
		}
		const size_t have = r.offset < exeSize ? std::min<size_t>(r.length, exeSize - r.offset) : 0;
		if (have == r.length && memcmp(exe + r.offset, r.data, r.length) == 0) continue;  // already there
		if ((size_t)r.offset + r.length <= expectedBase) {
			// Inside the original: every word must be the original or already this mod's.
			const uint32_t lo = r.offset & ~3u, hi = (r.offset + r.length + 3) & ~3u;
			const uint8_t *orig = hi <= expectedBase && hi <= exeSize ? originalAt(lo, hi - lo) : nullptr;
			if (!orig) return MergeResult::Conflict;
			uint8_t word[4];
			bool keepTheirs = false;
			for (uint32_t w = lo; w < hi && !keepTheirs; w += 4) {
				memcpy(word, orig + (w - lo), 4);
				for (uint32_t b = 0; b < 4; ++b)
					if (w + b >= r.offset && w + b < r.offset + r.length) word[b] = r.data[w + b - r.offset];
				if (memcmp(exe + w, word, 4) != 0 && memcmp(exe + w, orig + (w - lo), 4) != 0) keepTheirs = true;
			}
			// The ISO's own change right next to this hook (e.g. DX Tech's stage
			// select code just after the all-stages hook) is its own feature at this
			// spot: keep it. Only words whose original is known can be compared.
			for (uint32_t w = lo >= NEIGHBOR_BYTES ? lo - NEIGHBOR_BYTES : 0; w < hi + NEIGHBOR_BYTES && !keepTheirs; w += 4) {
				if (w >= lo && w < hi) continue;
				if (w + 4 > expectedBase || w + 4 > exeSize) break;
				const uint8_t *known = originalAt(w, 4);
				if (known && memcmp(exe + w, known, 4) != 0) keepTheirs = true;
			}
			if (keepTheirs) {
				if (++g_lastKeptSpots > MAX_KEPT_SPOTS) return MergeResult::Conflict;
				continue;  // the ISO's own feature at this spot stays
			}
		} else {
			if (r.offset < expectedBase) return MergeResult::Conflict;  // straddles the original's end
			for (size_t i = 0; i < have; ++i)
				if (r.offset + i < loadedEnd && exe[r.offset + i] != 0) return MergeResult::Conflict;  // the ISO's own code
		}
		memcpy(out->data() + r.offset, r.data, r.length);
	}
	if (exeSize < HEADER_HI) return MergeResult::Damaged;
	for (uint32_t at = HEADER_LO; at < HEADER_HI; at += 4) {
		const uint32_t mine = Read32(header + (at - HEADER_LO)), theirs = Read32(exe + at);
		const uint32_t value = std::max(mine, theirs);
		for (int b = 0; b < 4; ++b) (*out)[at + b] = (uint8_t)(value >> (8 * b));
	}
	return MergeResult::Merged;
}

bool ApplyPatch(const uint8_t *patch, size_t patchSize, const uint8_t *base, size_t baseSize,
	std::vector<uint8_t> *out, std::string *reason, bool *restored) {
	auto fail = [&](const char *why) { if (reason) *reason = why; return false; };
	if (restored) *restored = false;
	if (!patch || !base || !out) return fail("missing data");
	if (patchSize < HEADER_BYTES || memcmp(patch, "T6MD", 4) != 0)
		return fail(DAMAGED);
	const uint32_t version = Read32(patch + 4);
	if (version < 1 || version > 3)
		return fail(DAMAGED);
	const uint32_t expectedBase = Read32(patch + 8);
	const uint32_t targetSize = Read32(patch + 44);
	const uint32_t packedSize = Read32(patch + 80);
	if (packedSize > patchSize - HEADER_BYTES || targetSize < expectedBase || targetSize > 24 * 1024 * 1024)
		return fail(DAMAGED);
	if (baseSize < expectedBase) return fail(NOT_ORIGINAL);
	const auto &baseSha = *(const std::array<uint8_t, 32> *)(patch + 12);
	std::string body;
	if (!decompress_string(std::string((const char *)patch + HEADER_BYTES, packedSize), &body) || body.size() < 4)
		return fail(DAMAGED);
	if (Sha256(base, expectedBase) != baseSha) {
		// An already modded executable: keep it, add only what it lacks (Update 72).
		const size_t restoreAt = HEADER_BYTES + packedSize;
		if (version < 2 || patchSize - restoreAt < 4) return fail(NOT_ORIGINAL);
		const uint32_t restorePacked = Read32(patch + restoreAt);
		if (restorePacked > patchSize - restoreAt - 4) return fail(DAMAGED);
		std::string restoreBody;
		if (!decompress_string(std::string((const char *)patch + restoreAt + 4, restorePacked), &restoreBody))
			return fail(DAMAGED);
		std::vector<Run> runs, original;
		if (!ParseRuns(body, &runs) || !ParseRuns(restoreBody, &original)) return fail(DAMAGED);
		switch (MergeIntoModded(runs, original, expectedBase, targetSize, base, baseSize, out)) {
		case MergeResult::Merged:
			if (restored) *restored = true;
			return true;
		case MergeResult::Conflict:
			out->clear();
			return fail(KEPT_AS_IS);
		default:
			out->clear();
			return fail(DAMAGED);
		}
	}

	out->assign(targetSize, 0);
	memcpy(out->data(), base, expectedBase);
	if (!ApplyRuns(body, out->data(), out->size())) { out->clear(); return fail(DAMAGED); }
	if (Sha256(out->data(), out->size()) != *(const std::array<uint8_t, 32> *)(patch + 48)) {
		out->clear();
		return fail("A RollbackPSPTekken file doesn't match this game. Reinstall the app.");
	}
	return true;
}

bool SwitchOffFeatures(const uint8_t *patch, size_t patchSize, uint32_t enabled, std::vector<uint8_t> *exe) {
	if (!patch || !exe || patchSize < HEADER_BYTES || memcmp(patch, "T6MD", 4) != 0 || Read32(patch + 4) != 3) return false;
	// Skip the runs and the restore section to the feature groups.
	size_t at = HEADER_BYTES;
	const uint32_t packedSize = Read32(patch + 80);
	if (packedSize > patchSize - at) return false;
	at += packedSize;
	if (patchSize - at < 4) return false;
	const uint32_t restorePacked = Read32(patch + at);
	at += 4;
	if (restorePacked > patchSize - at) return false;
	at += restorePacked;
	if (patchSize - at < 4) return false;
	const uint32_t groups = Read32(patch + at);
	at += 4;
	for (uint32_t g = 0; g < groups; ++g) {
		if (patchSize - at < 8) return false;
		const uint32_t bit = Read32(patch + at), size = Read32(patch + at + 4);
		at += 8;
		if (size > patchSize - at) return false;
		const size_t groupAt = at;
		at += size;
		if (enabled & bit) continue;
		std::string body;
		if (!decompress_string(std::string((const char *)patch + groupAt, size), &body) || body.size() < 4) return false;
		const uint8_t *p = (const uint8_t *)body.data();
		const size_t end = body.size();
		const uint32_t count = Read32(p);
		size_t q = 4;
		for (uint32_t i = 0; i < count; ++i) {
			if (end - q < 8) return false;
			const uint32_t offset = Read32(p + q), length = Read32(p + q + 4);
			q += 8;
			if (length > (end - q) / 2) return false;
			const uint8_t *on = p + q, *off = p + q + length;
			q += 2 * (size_t)length;
			// A modded ISO may keep its own code here: then it stays as it is.
			if (offset <= exe->size() && length <= exe->size() - offset && memcmp(exe->data() + offset, on, length) == 0)
				memcpy(exe->data() + offset, off, length);
		}
		if (q != end) return false;
	}
	return at == patchSize;
}

void SetActiveFeatures(uint32_t features) {
	g_activeFeatures = features;
}

uint32_t ActiveFeatures() {
	return g_activeFeatures;
}

bool PatchBootExecutable(std::string_view discID, const uint8_t *elf, size_t elfSize,
	std::vector<uint8_t> *out, std::string *reason, uint32_t enabled) {
	if (reason) reason->clear();
	if (discID != "ULUS10466") return false;
	size_t size = 0;
	std::unique_ptr<uint8_t[]> patch(g_VFS.ReadFile(ASSET_PATH, &size));
	if (!patch) {
		if (reason) *reason = "A RollbackPSPTekken file is missing. Reinstall the app.";
		return false;
	}
	bool restored = false;
	const bool applied = ApplyPatch(patch.get(), size, elf, elfSize, out, reason, &restored);
	if (applied && (enabled & FEATURE_ALL) != FEATURE_ALL && !SwitchOffFeatures(patch.get(), size, enabled, out)) {
		out->clear();
		if (reason) *reason = DAMAGED;
		return false;
	}
	if (applied && restored && reason) *reason = MERGED;
	return applied;
}

void SetBootExecutableDigest(const uint8_t *elf, size_t size) {
	g_bootDigest = elf && size ? Sha256(elf, size) : std::array<uint8_t, 32>{};
}

const std::array<uint8_t, 32> &BootExecutableDigest() {
	return g_bootDigest;
}

void SetBootNotice(bool installed, std::string_view reason) {
	std::lock_guard<std::mutex> guard(g_noticeLock);
	g_noticePending = true;
	g_noticeInstalled = installed;
	g_noticeReason = reason;
}

bool TakeBootNotice(bool *installed, std::string *reason) {
	std::lock_guard<std::mutex> guard(g_noticeLock);
	if (!g_noticePending)
		return false;
	g_noticePending = false;
	*installed = g_noticeInstalled;
	*reason = g_noticeReason;
	return true;
}

}  // namespace Tekken6Mods
