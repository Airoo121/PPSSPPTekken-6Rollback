# Tekken 6 Rollback PPSSPP

Tekken 6 Rollback PPSSPP is a custom fork of the original PPSSPP emulator, focused on improving the online multiplayer experience of Tekken 6 through rollback netcode and enhanced networking features.

This project aims to provide smoother, more responsive, and more consistent online matches while preserving the original PPSSPP emulation experience.

## Features

- **GGPO-Based Rollback Netcode** – Rollback networking designed to reduce the perceived impact of online latency.
- **Automatic Input Delay** – Dynamically adjusts input delay based on network conditions.
- **Rollback Profiles** – Configurable networking profiles for different gameplay preferences.
- **Network Statistics Overlay** – Displays useful online connection information during matches.
- **Enhanced Multiplayer** – Custom networking improvements focused on Tekken 6.
- **Lobby and Global Chat** – In-emulator communication for multiplayer players.
- **Built-in Tekken 6 Features** – Open the original Tekken 6 USA game and the lobby system, rank overlay and all multiplayer stages are added automatically. No modded ISO needed.
- **Lobby Picker** – On the NETWORK menu, highlight BATTLE LOBBY and press L/R to choose ROLLBACK LOBBY, BTLLOBBY or Room 01-20.
- **Rollback over LAN/VPN** – The built-in ad hoc server includes the rollback relay, so you can play rollback matches over LAN or VPN without the internet relay.
- **Video Recording** – Record your matches to video with game audio, using an on-screen record button, with optional REC indicator, timer and on-screen stats.
- **Instant Replay** – Save the last 15, 30, 60 or 120 seconds of play as a video with one tap of the replay button.
- **Android and Windows Support** – Designed for both mobile and desktop platforms.

## Project Goals

The main objective is to bring a more modern online fighting-game experience to Tekken 6 on PPSSPP.

The project focuses on improving online responsiveness, connection stability, multiplayer accessibility, and the overall player experience.

## Source Code

The complete source code for each release is published in this repository, one branch per release. In each branch, the first commit is the unmodified upstream PPSSPP source it is based on ([`3c6c7f5`](https://github.com/hrydgard/ppsspp/commit/3c6c7f548b1582956478779952e424e2e3ed8ddd)) and the second commit adds the release, so `git diff HEAD~1 HEAD` shows every change. Build steps and license details are in `ROLLBACK-SOURCE.md` in each branch.

| Release | Source code |
|---|---|
| v1.0.6.1 | [`source-v1.0.6.1`](https://github.com/Airoo121/PPSSPPTekken-6Rollback/tree/source-v1.0.6.1) |
| v1.0.6 | [`source-v1.0.6`](https://github.com/Airoo121/PPSSPPTekken-6Rollback/tree/source-v1.0.6) |

## Credits and Acknowledgments

### Original PPSSPP Emulator

This project is based on the original PPSSPP, a free and open-source PlayStation Portable emulator.

**Original Creator:** Henrik Rydgård (hrydgard)

**Original PPSSPP Contributors:** All developers and community members who have contributed to the PPSSPP project.

- Original Repository: https://github.com/hrydgard/ppsspp
- Official Website: https://www.ppsspp.org/

Special thanks to Henrik Rydgård and the entire PPSSPP development community for creating and maintaining the emulator that makes this project possible.

All original PPSSPP development credit belongs to its respective creators and contributors.

### Other components

- **GGPO** rollback library (MIT License) – https://github.com/pond3r/ggpo
- **aemu_postoffice** packet relay by Kethen (GPL-3.0) – https://github.com/Kethen/aemu_postoffice

## Disclaimer

Tekken 6 Rollback PPSSPP is an independent, community-developed modification and is not an official PPSSPP release.

This project is not affiliated with, endorsed by, or sponsored by the official PPSSPP development team, Sony Interactive Entertainment, or Bandai Namco Entertainment.

Tekken 6 and related trademarks belong to their respective owners.

No copyrighted game files are included in this project.

## License

This project is derived from PPSSPP, which is licensed under the GNU General Public License version 2.0 or later (GPL-2.0-or-later). All modifications are released under the same license. See [LICENSE](LICENSE) (GPL-2.0 text) and [PPSSPP-NOTICES.TXT](PPSSPP-NOTICES.TXT) (PPSSPP's original license file, including the PSPSDK notice).

The program also includes aemu_postoffice, which is licensed under the GNU General Public License version 3 (GPL-3.0). Because it is compiled into the program, the distributed builds as a whole are covered by GPL-3.0-or-later. Third-party components keep their own licenses and notices (see `PPSSPP-NOTICES.TXT` and the `ext/` folders in the source branches).

Original PPSSPP: https://github.com/hrydgard/ppsspp

---

*Built on PPSSPP. Enhanced for Tekken 6. Focused on rollback multiplayer.*
