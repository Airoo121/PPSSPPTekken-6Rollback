#pragma once

// v1.0.6 (2026-11-13): hand-off from a rollback restore of PSP RAM to the JIT
// source re-proof that runs at the end of the same state load.
//
// The merged restore (SaveState MergedHeadRestore, RollbackHeadDelta) leaves a
// 16 KiB block untouched when it differs from the checkpoint only by JIT tags
// (RollbackHeadDelta::KEPT_EMUHACK_ONLY) or not at all (0), after checking
// every kept tag sits over the checkpoint's own instruction
// (JitBlockCache::VerifyKeptRollbackTags). RAM there is byte-for-byte the
// pre-restore RAM, so a JIT block lying wholly inside such blocks needs no
// re-proof, no new tag and no new hash: it is exactly as valid as it was before
// the correction. Blocks touching a rewritten block (mark 1) are re-proven in
// full, as before. Set only for that one load (owner thread), then cleared.
//
// v1.0.7 (2026-12-19): code pages are tracked like other RAM, so a block the
// write tracker says is unchanged is skipped without a compare (mark 0) even
// when live RAM holds JIT tags there that the checkpoint stores stripped. Such
// a block was not written since the checkpoint, so its tags are the ones the
// checkpoint was captured with, over the same instructions.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace RollbackRestoreSkip {

constexpr uint32_t RAM_BASE = 0x08000000;  // PSP physical address of guest[0]
constexpr size_t BLOCK_BYTES = 16 * 1024;  // RollbackHeadDelta::BLOCK_BYTES

inline bool IsEmuhackWord(uint32_t word) {
	return (word & 0xFC000000) == 0x68000000;  // MIPS_IS_EMUHACK (Core/MIPS/MIPS.h)
}

struct Info {
	const uint8_t *marks = nullptr;  // one per 16 KiB block: 0 equal, 1 rewritten, 2 kept
	const uint8_t *root = nullptr;   // the checkpoint's RAM image (clean code), guest[0] = RAM_BASE
	size_t bytes = 0;
	bool active = false;
	// v1.0.6: true if PSP RAM `ram` at `address` equals `clean` over `length`
	// bytes, reading each emuhack word in a kept block as the checkpoint's word
	// there (it is a verified JIT tag over that very instruction). Used by the
	// function-hash bulk check, which compares clean code and would otherwise
	// decode every kept tag (~15 ms per rollback on the Samsung).
	bool MatchesIgnoringKeptTags(const uint8_t *clean, const uint8_t *ram, uint32_t address, size_t length) const {
		if (memcmp(clean, ram, length) == 0) return true;
		const uint32_t phys = address & 0x1FFFFFFF;
		if (!active || !root || (address & 3) || (length & 3) || phys < RAM_BASE || phys - RAM_BASE + length > bytes) return false;
		const size_t base = phys - RAM_BASE;
		constexpr size_t CHUNK = 64;
		for (size_t at = 0; at < length; at += CHUNK) {
			const size_t n = length - at < CHUNK ? length - at : CHUNK;
			if (memcmp(clean + at, ram + at, n) == 0) continue;
			for (size_t w = at; w < at + n; w += 4) {
				uint32_t c, r;
				memcpy(&c, clean + w, 4);
				memcpy(&r, ram + w, 4);
				if (c == r) continue;
				// v1.0.7: an untouched block (mark 0) may hold tags too. Code pages
				// are no longer always compared (RollbackWriteTracker), and one not
				// written since the checkpoint held these very tags when it was
				// captured; the checkpoint stores them stripped to the hidden word.
				if (!IsEmuhackWord(r) || marks[(base + w) / BLOCK_BYTES] == 1) return false;
				uint32_t original;
				memcpy(&original, root + base + w, 4);
				if (original != c) return false;
			}
		}
		return true;
	}
	// Mark of the block holding PSP address `address` (physical bits only); 1
	// (rewritten = re-prove) outside RAM.
	uint8_t MarkAt(uint32_t address) const {
		const uint32_t phys = address & 0x1FFFFFFF;
		if (!active || !marks || phys < RAM_BASE || phys - RAM_BASE >= bytes) return 1;
		return marks[(phys - RAM_BASE) / BLOCK_BYTES];
	}
	// True when [address, address + length) touches no rewritten block.
	bool RangeKept(uint32_t address, uint32_t length) const {
		if (!active || !length) return false;
		const uint32_t phys = address & 0x1FFFFFFF;
		if (phys < RAM_BASE || phys - RAM_BASE + (size_t)length > bytes) return false;
		const size_t first = (phys - RAM_BASE) / BLOCK_BYTES, last = (phys - RAM_BASE + length - 1) / BLOCK_BYTES;
		for (size_t block = first; block <= last; ++block)
			if (marks[block] == 1) return false;
		return true;
	}
};

inline Info &Current() {
	static Info info;
	return info;
}

// Report counters.
struct Stats {
	std::atomic<uint64_t> keptBlocks{0};      // 16 KiB blocks kept (mark 2)
	std::atomic<uint64_t> verifiedTags{0};    // kept JIT tags checked
	std::atomic<uint64_t> fallbacks{0};       // verification failed: root copied over kept blocks
	std::atomic<uint64_t> fastJitBlocks{0};   // JIT blocks kept without re-proof
	std::atomic<uint64_t> provenJitBlocks{0}; // JIT blocks re-proven in full during fast restores
};
inline Stats &Counters() {
	static Stats stats;
	return stats;
}

}  // namespace RollbackRestoreSkip
