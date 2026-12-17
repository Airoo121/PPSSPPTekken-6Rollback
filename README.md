# RollbackPSPTekken v1.0.6.2 – Source Code

This branch contains the complete source code of **RollbackPSPTekken v1.0.6.2**
([release](https://github.com/Airoo121/PPSSPPTekken-6Rollback/releases/tag/v1.0.6.2)),
a fork of the PPSSPP emulator with rollback netcode for Tekken 6 on Android and Windows.

## Features in this version

- **GGPO-Based Rollback Netcode** for Tekken 6 (USA, ULUS10466), PC and Android.
- **Automatic Input Delay** by ping, with Response, Standard and Fluidity rollback profiles
  (Ultra Low-Latency Mode no longer caps it at 2F).
- **Rollback Netcode settings section** and a **Tekken 6 Enhanced Features** pop-up with
  per-feature switches: Automatic lobby, Lobby selector, All multiplayer stages, Rank progress.
- **Report a Problem**: a .zip of match logs with IP/MAC addresses, player names, PC user name
  and chat removed.
- **No lost taps during stutters**, crash and disconnect fixes, settings held during matches.
- **Network Statistics Overlay**, **Lobby and Global Chat**, **Rollback over LAN/VPN**,
  **Video Recording** and **Instant Replay**.

## Source, building and license

- This branch builds on [`source-v1.0.6.1`](https://github.com/Airoo121/PPSSPPTekken-6Rollback/tree/source-v1.0.6.1):
  its first commit is the unmodified upstream PPSSPP source
  ([`3c6c7f5`](https://github.com/hrydgard/ppsspp/commit/3c6c7f548b1582956478779952e424e2e3ed8ddd)),
  then v1.0.6.1, then one commit with this release, so `git diff HEAD~1 HEAD` shows every change
  from v1.0.6.1 to v1.0.6.2.
- **[ROLLBACK-SOURCE.md](ROLLBACK-SOURCE.md)** lists the modifications, licenses and the exact
  Windows and Android build steps.
- **Submodules:** GitHub's "Download ZIP" and the release's "Source code" downloads leave out the
  submodules (FFmpeg, glslang, SPIRV-Cross and others). Clone with
  `git clone --recursive -b source-v1.0.6.2 https://github.com/Airoo121/PPSSPPTekken-6Rollback.git`,
  or run `git submodule update --init --recursive` in an existing clone. The release also has
  `RollbackPSPTekken.v1.0.6.2.Source.zip`, a self-contained copy of this tree.
- License: GPL-2.0-or-later (PPSSPP and all modifications, see [LICENSE.TXT](LICENSE.TXT)).
  The included aemu_postoffice is GPL-3.0, so the builds as a whole are GPL-3.0-or-later.

## Credits

Based on [PPSSPP](https://github.com/hrydgard/ppsspp) by Henrik Rydgård and the PPSSPP
contributors. Uses [GGPO](https://github.com/pond3r/ggpo) (MIT) and
[aemu_postoffice](https://github.com/Kethen/aemu_postoffice) by Kethen (GPL-3.0).

Not an official PPSSPP release. Tekken 6 belongs to Bandai Namco; no game files are included.
