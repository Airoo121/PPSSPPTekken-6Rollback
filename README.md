# RollbackPSPTekken v1.0.7.1 – Source Code

This branch contains the complete source code of **RollbackPSPTekken v1.0.7.1**
([release](https://github.com/Airoo121/PPSSPPTekken-6Rollback/releases/tag/v1.0.7.1)),
a fork of the PPSSPP emulator with rollback netcode for Tekken 6 on Android and Windows.

## Features in this version

- **New in v1.0.7.1:** no more choppy sound in online matches, and no 6 second "syncing" freeze
  after a round.
- **GGPO-Based Rollback Netcode** for Tekken 6 (USA, ULUS10466), PC and Android, with lower input
  lag and lighter rollback than v1.0.6.2.
- **Automatic Input Delay** by ping, with Response, Standard and Fluidity rollback profiles.
- **UDP options**: ad hoc server by UDP, and an optional direct UDP connection between players.
- **Smooth intro movies** and cleaner sound when the connection stops.
- **New maps**: Mishima Estate in Practice, Practice (Wall On / Wall Off) in multiplayer.
- **PPSSPP 2.0 style main screen**, and network statistics with opacity, size and transparency.
- **Report a Problem**: a readable match summary, with private data removed.
- **Tekken 6 Enhanced Features**, **Lobby and Global Chat**, **Rollback over LAN/VPN**,
  **Video Recording** and **Instant Replay**.

## Source, building and license

- This branch builds on [`source-v1.0.7`](https://github.com/Airoo121/PPSSPPTekken-6Rollback/tree/source-v1.0.7):
  its first commit is the unmodified upstream PPSSPP source
  ([`3c6c7f5`](https://github.com/hrydgard/ppsspp/commit/3c6c7f548b1582956478779952e424e2e3ed8ddd)),
  then v1.0.6.1, v1.0.6.2 and v1.0.7, then one commit with this release, so `git diff HEAD~1 HEAD` shows every change
  from v1.0.7 to v1.0.7.1.
- **[ROLLBACK-SOURCE.md](ROLLBACK-SOURCE.md)** lists the modifications, licenses and the exact
  Windows and Android build steps.
- **Submodules:** GitHub's "Download ZIP" and the release's "Source code" downloads leave out the
  submodules (FFmpeg, glslang, SPIRV-Cross and others). Clone with
  `git clone --recursive -b source-v1.0.7.1 https://github.com/Airoo121/PPSSPPTekken-6Rollback.git`,
  or run `git submodule update --init --recursive` in an existing clone. The release also has
  `RollbackPSPTekken.v1.0.7.1.Source.zip`, a self-contained copy of this tree.
- License: GPL-2.0-or-later (PPSSPP and all modifications, see [LICENSE.TXT](LICENSE.TXT)).
  The included aemu_postoffice is GPL-3.0, so the builds as a whole are GPL-3.0-or-later.

## Credits

Based on [PPSSPP](https://github.com/hrydgard/ppsspp) by Henrik Rydgård and the PPSSPP
contributors. Uses [GGPO](https://github.com/pond3r/ggpo) (MIT) and
[aemu_postoffice](https://github.com/Kethen/aemu_postoffice) by Kethen (GPL-3.0).

Not an official PPSSPP release. Tekken 6 belongs to Bandai Namco; no game files are included.
