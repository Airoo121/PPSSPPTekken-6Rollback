# GGPO synchronization core

Source: https://github.com/pond3r/ggpo
Commit: 7ddadef8546a7d99ff0b3530c6056bc8ee4b9c0a
License: MIT (LICENSE preserved). Original file hashes: upstream-files.json.

This is the original Sync/InputQueue/GameInput synchronization core, not the GGPO
UDP backend or its peer handshake. PPSSPP retains its own native/relay transport.
Flycast's emulator callbacks informed the integration design; no Flycast files
are copied here. The original Linux platform files are incomplete and unused.

Local changes: private namespace; portable exception-based assertions with no
modal dialogs or process exit; logging disabled; portable callback declaration;
76-byte input capacity for the two-player adapter; configurable prediction filter;
checked callback failures, initialized callback table and safe buffer destruction;
bounded diagnostic formatting and input queue discard accounting. Imported
source whitespace is normalized. A deferred rollback begin/end interface lets
the emulator execute and commit replay frames without recursive advance callbacks.

The UDP message header is included solely for Sync's connect_status type. Its
network codec is not compiled. The expanded input size is not compatible with the
original GGPO UDP bit codec. No network-facing GGPO API is exposed by this subset.
