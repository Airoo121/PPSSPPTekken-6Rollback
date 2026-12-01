# RollbackPSPTekken v1.0.6.1 – Source Code

This branch contains the complete source code of **RollbackPSPTekken v1.0.6.1**
([release](https://github.com/Airoo121/PPSSPPTekken-6Rollback/releases/tag/v1.0.6.1)),
a fork of the PPSSPP emulator with rollback netcode for Tekken 6 on Android and Windows.

## Features in this version

- **GGPO-Based Rollback Netcode** for Tekken 6 (USA, ULUS10466), PC and Android.
- **Automatic Input Delay** by ping, with Response, Standard and Fluidity rollback profiles.
- **Network Statistics Overlay**, **Lobby and Global Chat**.
- **Built-in Tekken 6 Features** – the original game gets the lobby system, rank overlay and all multiplayer stages at boot.
- **Lobby Picker** – BATTLE LOBBY + L/R: ROLLBACK LOBBY, BTLLOBBY or Room 01-20.
- **Rollback over LAN/VPN** – packet relay built into the ad hoc server.
- **Video Recording** and **Instant Replay** (last 15/30/60/120 seconds).

## Source, building and license

- The first commit of this branch is the unmodified upstream PPSSPP source it is based on
  ([`3c6c7f5`](https://github.com/hrydgard/ppsspp/commit/3c6c7f548b1582956478779952e424e2e3ed8ddd));
  the next commit adds this release, so the diff between them shows every change.
- **[ROLLBACK-SOURCE.md](ROLLBACK-SOURCE.md)** lists the modifications, licenses and the exact
  Windows and Android build steps.
- **Submodules:** GitHub's "Download ZIP" leaves out the submodules (FFmpeg, glslang,
  SPIRV-Cross and others). Clone with
  `git clone --recursive -b source-v1.0.6.1 https://github.com/Airoo121/PPSSPPTekken-6Rollback.git`,
  or run `git submodule update --init --recursive` in an existing clone.
- License: GPL-2.0-or-later (PPSSPP and all modifications, see [LICENSE.TXT](LICENSE.TXT)).
  The included aemu_postoffice is GPL-3.0, so the builds as a whole are GPL-3.0-or-later.

## Credits

Based on [PPSSPP](https://github.com/hrydgard/ppsspp) by Henrik Rydgård and the PPSSPP
contributors. Uses [GGPO](https://github.com/pond3r/ggpo) (MIT) and
[aemu_postoffice](https://github.com/Kethen/aemu_postoffice) by Kethen (GPL-3.0).

Not an official PPSSPP release. Tekken 6 belongs to Bandai Namco; no game files are included.
