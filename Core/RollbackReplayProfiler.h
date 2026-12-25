#pragma once

// Rollback correction profiler (Windows only, diagnostics).
//
// While a correction runs (restore + replayed frames), a helper thread samples
// the emulation thread's instruction pointer every ~250 us and a few return
// addresses found on its stack. Counts go to the round report as module-relative
// addresses; names are resolved offline from the build's PDB, so the game does no
// symbol work. Off unless RollbackReplayProfiler = True in ppsspp.ini. Sampling
// only reads the thread's registers and stack: game state is untouched.

namespace json { class JsonWriter; }

namespace RollbackReplayProfiler {

// Called on the emulation thread at correction start (true) and end (false).
void SetCorrectionActive(bool active);
// Clears the counts (a new round starts).
void ResetRound();
// Writes this round's counts so far as a "replayProfile" object.
void WriteReport(json::JsonWriter &j);

}  // namespace RollbackReplayProfiler
