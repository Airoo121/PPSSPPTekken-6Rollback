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

// Version 4 add-ons (2026-12-24): what an already modded ISO gets. Each is one
// feature with its own code, built for system memory (see make_ulus10466_mods.py).
// Until 2026-12-24 the mod's code went to its usual address in the file. SOLARIS 6
// keeps its own code and its ELF program headers there, so they were overwritten and
// the game could not load.
namespace {

constexpr uint32_t KERNEL_MEMORY = 0x08000000, KERNEL_MEMORY_END = 0x08400000;
constexpr uint32_t USER_MEMORY_END = 0x0A000000;
constexpr uint32_t PHDR_BYTES = 32;

struct AddonSpot { uint32_t address, length, flags; const uint8_t *before, *after; };
constexpr uint32_t ADDON_MOVES_HEAP = 1;  // changes where the game puts its data (the stage pools)
struct Addon {
	uint32_t feature, flags, address, size;
	const uint8_t *code;
	std::vector<AddonSpot> spots;
};
enum AddonSpotFlags : uint32_t {
	SPOT_OPTIONAL = 1,  // left out alone when the ISO changed it
	SPOT_ALWAYS = 2,    // added even with the feature switched off
	SPOT_WATCH = 4,     // only tells whether the ISO has its own version; never written
};

// Bounds-checked reader of little endian data.
struct Reader {
	const uint8_t *p;
	size_t left;
	bool ok = true;
	const uint8_t *Bytes(size_t n) {
		if (!ok || n > left) { ok = false; return nullptr; }
		const uint8_t *at = p;
		p += n; left -= n;
		return at;
	}
	uint32_t U32() { const uint8_t *at = Bytes(4); return at ? Read32(at) : 0; }
};

bool ParseAddons(const std::string &body, std::vector<Addon> *addons) {
	Reader r{(const uint8_t *)body.data(), body.size()};
	const uint32_t count = r.U32();
	for (uint32_t i = 0; i < count && r.ok; ++i) {
		Addon a{};
		a.feature = r.U32(); a.flags = r.U32(); a.address = r.U32(); a.size = r.U32();
		a.code = r.Bytes(a.size);
		if (a.address < KERNEL_MEMORY || a.address > KERNEL_MEMORY_END || a.size > KERNEL_MEMORY_END - a.address) return false;
		for (uint32_t n = r.U32(); n && r.ok; --n) {
			AddonSpot s{};
			s.address = r.U32(); s.length = r.U32(); s.flags = r.U32();
			s.before = r.Bytes(s.length); s.after = r.Bytes(s.length);
			a.spots.push_back(s);
		}
		addons->push_back(std::move(a));
	}
	return r.ok && r.left == 0;
}

// The program the PSP loads, by address.
struct LoadedElf {
	struct Segment { uint32_t offset, address, fileSize, memorySize; };
	std::vector<Segment> segments;

	bool Parse(const uint8_t *exe, size_t size) {
		if (size < 52 || memcmp(exe, "\x7f" "ELF\x01\x01", 6) != 0) return false;
		const uint32_t type = Read32(exe + 16) & 0xFFFF, headerBytes = Read32(exe + 40) >> 16;
		const uint32_t headers = Read32(exe + 28), headerCount = Read32(exe + 44) & 0xFFFF;
		if (type != 2 || headerBytes != PHDR_BYTES || !headerCount || headerCount > 64 ||
			headers > size || (size_t)headerCount * PHDR_BYTES > size - headers) return false;
		for (uint32_t i = 0; i < headerCount; ++i) {
			const uint8_t *h = exe + headers + i * PHDR_BYTES;
			if (Read32(h) != 1) continue;  // PT_LOAD
			const Segment s{Read32(h + 4), Read32(h + 8), Read32(h + 16), Read32(h + 20)};
			if (s.offset > size || s.fileSize > size - s.offset || s.fileSize > s.memorySize ||
				s.address >= USER_MEMORY_END || s.memorySize > USER_MEMORY_END - s.address) return false;
			segments.push_back(s);
		}
		return !segments.empty();
	}
	// File offset of `length` loaded bytes at `address`, or -1.
	int64_t Find(uint32_t address, uint32_t length) const {
		for (const Segment &s : segments)
			if (address >= s.address && length <= s.fileSize && address - s.address <= s.fileSize - length)
				return (int64_t)s.offset + (address - s.address);
		return -1;
	}
	// Code with fixed addresses behind the program, in the game's heap (DX Tech: 08D48494,
	// 09BD4120...). It only works while the heap stays laid out as the ISO's author had it.
	bool HasFixedHeapAddresses(const uint8_t *exe) const {
		constexpr uint32_t GAME_CONSTANT = 0x094F2095;  // a number in the original game, not an address
		constexpr uint32_t STACKS = 0x09F00000;         // threads' stacks at the top, not the heap
		uint32_t end = 0;
		for (const Segment &s : segments) end = std::max(end, s.address + s.memorySize);
		for (const Segment &s : segments) {
			const uint8_t *words = exe + s.offset;
			const uint32_t count = s.fileSize / 4;
			for (uint32_t i = 0; i < count; ++i) {
				const uint32_t lui = Read32(words + i * 4), reg = (lui >> 16) & 31;
				if (lui >> 21 != 0x1E0) continue;
				for (uint32_t n = i + 1; n < count && n <= i + 8; ++n) {
					const uint32_t w = Read32(words + n * 4), op = w >> 26;
					const bool load = (op >= 32 && op <= 46) || op == 49 || op == 57;
					if (((w >> 21) & 31) == reg && (op == 9 || op == 13 || load)) {
						const uint32_t low = w & 0xFFFF;
						const uint32_t address = (lui << 16) + (op == 13 ? low : (uint32_t)(int32_t)(int16_t)low);
						if (address >= end && address < STACKS && address != GAME_CONSTANT) return true;
						break;
					}
					if (op == 15 && ((w >> 16) & 31) == reg) break;
				}
			}
		}
		return false;
	}
};

const char *FeatureName(uint32_t feature) {
	switch (feature) {
	case FEATURE_LOBBY: return "automatic lobby";
	case FEATURE_LOBBY_SELECTOR: return "lobby selector";
	case FEATURE_STAGES: return "multiplayer stages";
	default: return "feature";
	}
}

}  // namespace

// Where a version 4 patch keeps its add-ons (behind the runs, the restore section
// and the feature groups), or 0.
static size_t AddonOffset(const uint8_t *patch, size_t patchSize) {
	if (!patch || patchSize < HEADER_BYTES || memcmp(patch, "T6MD", 4) != 0 || Read32(patch + 4) != 4) return 0;
	Reader r{patch + 80, patchSize - 80};
	r.Bytes(r.U32());
	r.Bytes(r.U32());
	for (uint32_t groups = r.U32(); groups && r.ok; --groups) {
		r.U32();
		r.Bytes(r.U32());
	}
	return r.ok ? (size_t)(r.p - patch) : 0;
}

bool AddToModded(const uint8_t *patch, size_t patchSize, uint32_t enabled, const uint8_t *exe, size_t exeSize,
	std::vector<uint8_t> *out, std::vector<CodeBlock> *code, std::string *reason, uint32_t *isoFeatures) {
	auto fail = [&](const char *why) { out->clear(); code->clear(); if (reason) *reason = why; return false; };
	if (isoFeatures) *isoFeatures = 0;
	out->clear();
	code->clear();
	const size_t at = AddonOffset(patch, patchSize);
	if (!at) return fail(DAMAGED);
	Reader section{patch + at, patchSize - at};
	const uint32_t packedSize = section.U32();
	const uint8_t *packed = section.Bytes(packedSize);
	std::string body;
	std::vector<Addon> addons;
	if (!packed || section.left || !decompress_string(std::string((const char *)packed, packedSize), &body) || !ParseAddons(body, &addons))
		return fail(DAMAGED);
	LoadedElf elf;
	if (!elf.Parse(exe, exeSize)) return fail(KEPT_AS_IS);

	std::string added, leftOut;
	out->assign(exe, exe + exeSize);
	for (const Addon &a : addons) {
		auto original = [&](const AddonSpot &s) {
			const int64_t file = elf.Find(s.address, s.length);
			return file >= 0 && memcmp(exe + file, s.before, s.length) == 0;
		};
		// A feature is added whole or not at all: the ISO must still have the game's
		// own code at every spot. Otherwise it brings its own version, which stays.
		if (!std::all_of(a.spots.begin(), a.spots.end(), [&](const AddonSpot &s) { return (s.flags & SPOT_OPTIONAL) || original(s); })) {
			if (isoFeatures) *isoFeatures |= a.feature;
			continue;
		}
		const bool on = (enabled & a.feature) != 0;
		if (on && (a.flags & ADDON_MOVES_HEAP) && elf.HasFixedHeapAddresses(exe)) {
			leftOut += (leftOut.empty() ? "" : ", ") + std::string(FeatureName(a.feature));
			continue;
		}
		bool used = false;
		for (const AddonSpot &s : a.spots) {
			if ((s.flags & SPOT_WATCH) || (!on && !(s.flags & SPOT_ALWAYS)) || !original(s)) continue;
			memcpy(out->data() + elf.Find(s.address, s.length), s.after, s.length);
			used = true;
		}
		if (!used) continue;
		code->push_back({a.address, std::vector<uint8_t>(a.code, a.code + a.size)});
		if (on) added += (added.empty() ? "" : ", ") + std::string(FeatureName(a.feature));
	}
	if (code->empty()) return fail(KEPT_AS_IS);
	if (reason) *reason = "This Tekken 6 is modded, and all its own features were kept." + (added.empty() ? std::string() : " Added: " + added + ".") +
		(leftOut.empty() ? std::string() : " Not added, because they would break its own features: " + leftOut + ".");
	return true;
}

bool ApplyPatch(const uint8_t *patch, size_t patchSize, const uint8_t *base, size_t baseSize,
	std::vector<uint8_t> *out, std::string *reason) {
	auto fail = [&](const char *why) { if (reason) *reason = why; return false; };
	if (!patch || !base || !out) return fail("missing data");
	if (patchSize < HEADER_BYTES || memcmp(patch, "T6MD", 4) != 0)
		return fail(DAMAGED);
	const uint32_t version = Read32(patch + 4);
	if (version < 1 || version > 4)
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
	if (Sha256(base, expectedBase) != baseSha) return fail(NOT_ORIGINAL);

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
	if (!patch || !exe || patchSize < HEADER_BYTES || memcmp(patch, "T6MD", 4) != 0 || (Read32(patch + 4) != 3 && Read32(patch + 4) != 4)) return false;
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
	return Read32(patch + 4) == 3 ? at == patchSize : at < patchSize;  // version 4: the add-ons follow
}

void SetActiveFeatures(uint32_t features) {
	g_activeFeatures = features;
}

uint32_t ActiveFeatures() {
	return g_activeFeatures;
}

bool PatchBootExecutable(std::string_view discID, const uint8_t *elf, size_t elfSize,
	std::vector<uint8_t> *out, std::vector<CodeBlock> *code, std::string *reason, uint32_t enabled, uint32_t *active) {
	code->clear();
	if (reason) reason->clear();
	if (active) *active = 0;
	if (discID != "ULUS10466") return false;
	size_t size = 0;
	std::unique_ptr<uint8_t[]> patch(g_VFS.ReadFile(ASSET_PATH, &size));
	if (!patch) {
		if (reason) *reason = "A RollbackPSPTekken file is missing. Reinstall the app.";
		return false;
	}
	std::string why;
	if (ApplyPatch(patch.get(), size, elf, elfSize, out, &why)) {
		if ((enabled & FEATURE_ALL) != FEATURE_ALL && !SwitchOffFeatures(patch.get(), size, enabled, out)) {
			out->clear();
			if (reason) *reason = DAMAGED;
			return false;
		}
		if (active) *active = enabled & FEATURE_ALL;
		return true;
	}
	if (why != NOT_ORIGINAL) {
		if (reason) *reason = why;
		return false;
	}
	uint32_t isoFeatures = 0;
	if (!AddToModded(patch.get(), size, enabled, elf, elfSize, out, code, reason, &isoFeatures)) return false;
	// Rollback pairs players by their match features. The rank overlay only reads the
	// match and draws, and a modded ISO never gets it: it counts as a full game, as
	// modded ISOs always have. Its own stages count as the stage feature.
	if (active) *active = (enabled & (FEATURE_LOBBY | FEATURE_LOBBY_SELECTOR | FEATURE_STAGES)) | FEATURE_RANK | (isoFeatures & FEATURE_STAGES);
	return true;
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
