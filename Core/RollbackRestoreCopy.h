#pragma once

// Rollback restore: write back only the RAM blocks that differ.
//
// A correction restores a snapshot only a few frames old, so most of the 32 MiB
// of PSP RAM is already identical to it. Comparing reads both copies but writes
// only the changed blocks; a plain copy writes all 32 MiB, and on phones the
// writes are the expensive part. The result is always byte-for-byte identical
// to a full copy: nothing is skipped unless it is proven equal.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace RollbackRestoreCopy {

constexpr size_t BLOCK_BYTES = 4096;

inline size_t BlockCount(size_t bytes) {
	return (bytes + BLOCK_BYTES - 1) / BLOCK_BYTES;
}

// Makes destination[first..end blocks) equal to source; returns the number of
// bytes that differed (and were written).
// mayDiffer (optional, one byte per block): 0 = known equal, not compared.
inline size_t CopyChangedBlocks(uint8_t *destination, const uint8_t *source, size_t bytes, size_t firstBlock, size_t endBlock,
	const uint8_t *mayDiffer = nullptr) {
	size_t changed = 0;
	for (size_t block = firstBlock; block < endBlock; ++block) {
		const size_t offset = block * BLOCK_BYTES;
		if (offset >= bytes)
			break;
		if (mayDiffer && !mayDiffer[block])
			continue;
		const size_t count = bytes - offset < BLOCK_BYTES ? bytes - offset : BLOCK_BYTES;
		if (std::memcmp(destination + offset, source + offset, count) != 0) {
			std::memcpy(destination + offset, source + offset, count);
			changed += count;
		}
	}
	return changed;
}

}  // namespace RollbackRestoreCopy
