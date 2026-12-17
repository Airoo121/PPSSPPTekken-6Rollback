#pragma once

// v1.0.7: the user's three Tekken 6 USA (ULUS10466) mods - multiplayer lobby
// system, rank progress and all multiplayer stages - applied to the original
// game executable in memory at boot. The ISO is never touched.
//
// assets/tekken6/ulus10466-mods.bin (built by Tools/tekken6_mods/
// make_ulus10466_mods.py from the user's ISO builder) holds only the changed
// bytes and the appended mod code. It is applied only when the decrypted
// EBOOT matches the original executable byte for byte, and the result must
// match the builder's executable (with the combo hits/damage display left
// off) byte for byte; otherwise the game boots unmodified and the reason is
// logged.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Tekken6Mods {

constexpr char ASSET_PATH[] = "tekken6/ulus10466-mods.bin";

// v1.0.6.2 Enhanced Features switches (Settings > Networking), one bit each. The
// lobby chat bridge follows the master switch; the combo display stays off.
enum Feature : uint32_t {
	FEATURE_LOBBY = 1,           // automatic lobby: accepted players move to their own lobby
	FEATURE_LOBBY_SELECTOR = 2,  // L/R lobby picker (independent of the automatic lobby)
	FEATURE_STAGES = 4,          // all multiplayer stages selectable
	FEATURE_RANK = 8,            // rank progress
	FEATURE_ALL = 15,
};
// Features that change the match itself: both players need the same ones for rollback.
constexpr uint32_t MATCH_FEATURES = FEATURE_STAGES | FEATURE_RANK;
extern const char KEPT_AS_IS[];  // Update 72: a modded ISO left exactly as it is

// Rebuilds the modded executable from `base` with a "T6MD" patch. Checks the
// base and result SHA-256 recorded in the patch. Pure: no emulator state.
// Update 69/72: a version 2 patch also carries the original bytes at the places
// this mod and known mods change. A `base` that is not the original (an already
// modded ISO) keeps all of its own features: this mod's changes are added only
// where it still has the original code or empty space (`restored` = true then).
// If it has its own version of these features, nothing is added: false with
// KEPT_AS_IS, and the game runs exactly as the ISO is.
bool ApplyPatch(const uint8_t *patch, size_t patchSize, const uint8_t *base, size_t baseSize,
	std::vector<uint8_t> *out, std::string *reason, bool *restored = nullptr);

// Loader hook for the game's BOOT.BIN after decryption. True when `out` holds
// the modded executable; false with an empty reason when the game is not
// ULUS10466, or with the reason the mods were skipped. On success from an
// already modded ISO, `reason` says so (shown to the player).
// `enabled` (Feature bits) picks the features: a switched-off one keeps the
// original game code at its spots (a version 3 asset says which).
bool PatchBootExecutable(std::string_view discID, const uint8_t *elf, size_t elfSize,
	std::vector<uint8_t> *out, std::string *reason, uint32_t enabled = FEATURE_ALL);

// Puts back the original code of every feature not in `enabled`, only where `exe`
// holds this mod's bytes. False if the patch is not version 3 or is damaged.
bool SwitchOffFeatures(const uint8_t *patch, size_t patchSize, uint32_t enabled, std::vector<uint8_t> *exe);

// Feature bits the running game was booted with, plus 0x80000000 when the mods
// were applied at all (0: not applied).
void SetActiveFeatures(uint32_t features);
uint32_t ActiveFeatures();

// SHA-256 of the boot executable the game actually runs (all zero before a
// boot). Rollback includes it in its executable profile, so two players only
// start rollback with identical games.
void SetBootExecutableDigest(const uint8_t *elf, size_t size);
const std::array<uint8_t, 32> &BootExecutableDigest();

// Player-facing result of the last boot. The loader sets it; EmuScreen takes it
// once the game is on screen (at load time the screen is still black).
void SetBootNotice(bool installed, std::string_view reason);
bool TakeBootNotice(bool *installed, std::string *reason);

}  // namespace Tekken6Mods
