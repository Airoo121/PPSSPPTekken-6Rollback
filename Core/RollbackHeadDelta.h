#pragma once

// Cheaper rollback safety copy (the "recovery head").
//
// Before every correction the full guest RAM (32 MiB) used to be copied into
// the recovery head, and then the replay root was copied over guest RAM:
// two full copies per rollback (about 9 ms + 7 ms on a phone). The head is
// only read if the correction fails.
//
// Merged pass: while restoring the root, each block that differs between the
// current RAM (the head) and the root is first saved into the head buffer at
// its own offset and marked; equal blocks are neither saved nor rewritten.
// The head is therefore "root, except the marked blocks", and Complete()
// rebuilds the full head from the root only when a recovery needs it.
//
// Pure functions over buffers (no emulator state), so tests can check that the
// guest ends equal to the root and the completed head equals the old RAM.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace RollbackHeadDelta {

constexpr size_t BLOCK_BYTES = 16 * 1024;

inline size_t BlockCount(size_t bytes) {
	return (bytes + BLOCK_BYTES - 1) / BLOCK_BYTES;
}

// saved[] marks: 0 equal (not rewritten), 1 rewritten (old bytes in head),
// 2 kept: differs only where guest holds an emuhack word and root does not.
constexpr uint8_t KEPT_EMUHACK_ONLY = 2;

// v1.0.6 (2026-11-13): checkpoints store PSP code without JIT tags, live RAM
// has them, so every code block "differed" and was rewritten on every
// rollback, which then forced a full JIT re-proof. With keepEmuhackOnly, a
// block whose only differences are emuhack words in guest (root never holds
// one) is left as it is and marked KEPT_EMUHACK_ONLY; *emuhackDiffs counts those
// words so the caller can check every one is a valid JIT tag over the root's
// instruction (else it must copy root over the kept blocks).
inline bool IsEmuhackWord(uint32_t word) {
	return (word & 0xFC000000) == 0x68000000;  // MIPS_IS_EMUHACK (Core/MIPS/MIPS.h)
}
inline bool DiffersOnlyByEmuhacks(const uint8_t *guest, const uint8_t *root, size_t count, size_t *emuhacks) {
	if (count % 4) return false;
	size_t found = 0;
	// Tags are sparse: compare 64-byte chunks, words only inside differing ones.
	constexpr size_t CHUNK = 64;
	for (size_t chunk = 0; chunk < count; chunk += CHUNK) {
		const size_t n = count - chunk < CHUNK ? count - chunk : CHUNK;
		if (memcmp(guest + chunk, root + chunk, n) == 0) continue;
		for (size_t at = chunk; at < chunk + n; at += 4) {
			uint32_t g, r;
			memcpy(&g, guest + at, 4);
			memcpy(&r, root + at, 4);
			if (g == r) continue;
			if (!IsEmuhackWord(g) || IsEmuhackWord(r)) return false;
			++found;
		}
	}
	*emuhacks += found;
	return true;
}

// Restores blocks [firstBlock, endBlock) of guest from root. A block that
// differs is saved into head first and marked in saved[]. Returns the number
// of blocks rewritten. Disjoint block ranges may run on different threads.
// mayDiffer (optional, one byte per 4 KiB page): a page marked 0 is known to
// equal root (v1.0.6 write tracking); a block of such pages is not compared.
inline size_t RestoreBlocks(uint8_t *guest, const uint8_t *root, uint8_t *head, uint8_t *saved,
	size_t bytes, size_t firstBlock, size_t endBlock, const uint8_t *mayDiffer = nullptr,
	bool keepEmuhackOnly = false, size_t *emuhackDiffs = nullptr) {
	size_t rewritten = 0;
	constexpr size_t PAGES_PER_BLOCK = BLOCK_BYTES / 4096;
	for (size_t block = firstBlock; block < endBlock; ++block) {
		const size_t offset = block * BLOCK_BYTES;
		if (offset >= bytes) break;
		const size_t count = bytes - offset < BLOCK_BYTES ? bytes - offset : BLOCK_BYTES;
		if (mayDiffer) {
			bool any = false;
			const size_t firstPage = offset / 4096, endPage = (offset + count + 4095) / 4096;
			for (size_t page = firstPage; page < endPage && !any; ++page) any = mayDiffer[page] != 0;
			(void)PAGES_PER_BLOCK;
			if (!any) {
				saved[block] = 0;
				continue;
			}
		}
		if (memcmp(guest + offset, root + offset, count) == 0) {
			saved[block] = 0;
			continue;
		}
		if (keepEmuhackOnly && emuhackDiffs && DiffersOnlyByEmuhacks(guest + offset, root + offset, count, emuhackDiffs)) {
			saved[block] = KEPT_EMUHACK_ONLY;
			continue;
		}
		if (head) memcpy(head + offset, guest + offset, count);
		memcpy(guest + offset, root + offset, count);
		saved[block] = 1;
		++rewritten;
	}
	return rewritten;
}

// Fills every block of head not rewritten (mark != 1) from root, so head becomes
// the complete pre-correction RAM (kept blocks: the same code without JIT tags;
// a recovery always re-proves and re-tags JIT blocks).
inline void Complete(uint8_t *head, const uint8_t *root, const uint8_t *saved, size_t bytes) {
	const size_t blocks = BlockCount(bytes);
	for (size_t block = 0; block < blocks; ++block) {
		if (saved[block] == 1) continue;
		const size_t offset = block * BLOCK_BYTES;
		const size_t count = bytes - offset < BLOCK_BYTES ? bytes - offset : BLOCK_BYTES;
		memcpy(head + offset, root + offset, count);
	}
}

}  // namespace RollbackHeadDelta
