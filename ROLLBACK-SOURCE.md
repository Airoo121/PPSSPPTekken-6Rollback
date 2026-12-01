# RollbackPSPTekken v1.0.6 - corresponding source code

This tree is the complete corresponding source code of the **RollbackPSPTekken v1.0.6**
release (Windows `RollbackPSPTekken.v1.0.6.Windows.zip`, Android
`RollbackPSPTekken.v1.0.6.Android.apk`), published at
https://github.com/Airoo121/PPSSPPTekken-6Rollback/releases/tag/v1.0.6

RollbackPSPTekken is a modified version of **PPSSPP**, the PSP emulator by Henrik Rydgård
and the PPSSPP contributors (https://github.com/hrydgard/ppsspp). It adds GGPO-style
rollback netcode for Tekken 6 (USA, ULUS10466) on Android and Windows.

## Based on

Upstream PPSSPP commit `3c6c7f5` (2026-10-06, "Merge pull request #22433 from
hrydgard/softgpu-threading", https://github.com/hrydgard/ppsspp/commit/3c6c7f548b1582956478779952e424e2e3ed8ddd).
The first commit of this branch is that upstream tree, unmodified; the second commit adds
this release, so `git diff HEAD~1 HEAD` shows every modification.

Main modifications:
- `Core/GGPORollback.*`, `Core/Tekken6Rollback*`, `Core/Rollback*`: rollback session,
  input handling, save/restore and delay negotiation for Tekken 6.
- `ext/ggpo/`: GGPO rollback library (MIT, see `ext/ggpo/LICENSE`), adapted; see
  `ext/ggpo/UPSTREAM.md`.
- `Core/HLE/` (ad hoc networking, relay), `Core/SaveState.cpp`, `Core/MIPS/`, `Core/HW/`,
  `GPU/`: emulator changes needed by rollback.
- `ext/aemu_postoffice/`: the aemu_postoffice relay client/server (GPL-3.0), with local
  changes. It is included here as plain files instead of a submodule because the changes
  are not in the upstream repository (https://github.com/Kethen/aemu_postoffice).
- `Core/Capture/`, `UI/Rollback*`, `UI/CaptureSettingsScreen.*`, `Core/RollbackUpdater.*`,
  Android `Rollback*.java`: video capture, about/update screens and the in-app updater.
- `docs/GGPORollback.md`, `docs/rollback-*.md`, `Tools/rollback/`: design notes and tools.

## License

- PPSSPP and all modifications in this tree are licensed under the **GNU General Public
  License, version 2 or (at your option) any later version** - see `LICENSE.TXT`.
  Files added by RollbackPSPTekken that carry no license header are under the same
  license (GPL-2.0-or-later).
- `ext/aemu_postoffice/` is licensed under the **GNU GPL version 3**
  (`ext/aemu_postoffice/gpl-3.0.txt`). Because it is compiled into the program, the
  distributed RollbackPSPTekken binaries as a whole are covered by GPL-3.0-or-later.
- Third-party components keep their own licenses and notices, including:
  `ext/ggpo/` (MIT), `ext/at3_standalone/` (LGPL-2.1-or-later), and the other `ext/`
  libraries and submodules listed in `LICENSE.TXT` and their own folders.
- Tekken 6 is (c) Bandai Namco; no game files are included. You need your own copy.

## Building the release

Submodules (unmodified upstream versions, pinned by this commit): run
`git submodule update --init --recursive`.

### Windows (x64)
- Visual Studio 2026 (18) Community, MSVC toolset 14.51, Windows SDK.
- `MSBuild Windows\PPSSPP.sln /m /p:Configuration=Release /p:Platform=x64`
- Output: `PPSSPPWindows64.exe`, distributed as `RollbackPSPTekken v1.0.6.exe` next to
  the `assets` folder. `UnitTest.exe all` runs the unit tests (122 pass).

### Android
- JDK 21, Android SDK (compileSdk 37), NDK 29.0.14206865, Gradle wrapper in this tree.
- `gradlew :android:assembleNormalOptimized --init-script Tools/rollback/android/rollbackpsptekken.init.gradle -PANDROID_VERSION_CODE=1200587 -PANDROID_VERSION_NAME=v1.0.6`
- The init script only sets the application id `org.ppsspp.ppsspp.rollbacktest` and the
  app name `RollbackPSPTekken`.
- Output: `android/build/outputs/apk/normal/optimized/android-normal-optimized.apk`,
  signed with the PPSSPP repository's debug key (`android/debug.keystore`).

## Released files (SHA-256)

- Windows exe `RollbackPSPTekken v1.0.6.exe`: `b175b03eec0ab70dc4803471133d99e8de7c3b3897e244ce397de35a1b236601`
- Windows zip `RollbackPSPTekken.v1.0.6.Windows.zip`: `e2687f6a545f4f52b66ff7596d1e6fe238016e6107b383fcba0c85c60446d76c`
- Android `RollbackPSPTekken.v1.0.6.Android.apk`: `b68d26542a3a0ad0f28e3f1267b3d90a2aa55e2078ecfab426e6c09d1c53c31a`

Exact byte-for-byte rebuilds depend on the build paths and build date (embedded in the
binaries); the code itself rebuilds identically from this tree.
