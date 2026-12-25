"""Builds assets/tekken6/ulus10466-mods.bin: the lobby system, rank overlay and
all-stages mods for the original Tekken 6 USA executable, as a patch the fork
applies in memory at boot (Core/Tekken6Mods.cpp). The ISO is never touched.

Inputs:
  base    PPSSPP's decrypted dump of the retail EBOOT (PSP/SYSTEM/DUMP/ULUS10466_EBOOT.BIN).
          Only its first ELF_SIZE bytes are the executable; the rest is decrypt-buffer slack.
  builder C:\\TEKKEN MOD MAKER\\work\\lobby-iso\\build_lobby_iso.py (combine_executables)
  work    the folder holding rank-meter-test19-eboot.bin and lobby-system/

The asset holds only changed bytes and the appended mod code, never game code.

Format (little endian): "T6MD", u32 version 2, u32 base size, base sha256[32],
u32 target size, target sha256[32], u32 zlib size, zlib(u32 run count,
runs of (u32 offset, u32 length, bytes)). Target bytes not covered by a run are
copied from the base at the same offset.

Version 2 (Update 69, 2026-11-23) appends u32 zlib size, zlib(restore runs, same
layout): the original bytes at every place inside the original executable that
this mod or one of the user's known modded ISOs (--restore-from) changes - the
hooks and stubs, a few hundred bytes, no other game code. A modded ISO's
executable is put back to the original with them (checked against the base
sha256) before the mods are applied, so every player runs the same game.

Version 3 (2026-12-16, user: Enhanced Features switches) appends u32 group count,
then per group u32 feature bit, u32 zlib size, zlib(u32 run count, runs of
(u32 offset, u32 length, on bytes, off bytes)). The app applies a group's runs
only when that feature is switched off, and only where the executable holds this
mod's bytes (a modded ISO's own code is never touched). Groups never overlap.
  1 lobby system    the automatic lobby: the private lobby hooks and imports
  2 lobby selector  the L/R picker on BATTLE LOBBY (off: always ROLLBACK LOBBY)
The two lobby features are independent. The lobby group getter (-> ROLLBACK by
default) belongs to neither, so the picker works without the automatic lobby.
  4 stages          all multiplayer stages selectable (the stage memory budget and
                    loader stay: the rank overlay's per-frame hook goes through it)
  8 rank overlay    the rank meter hooks
The combo display stays off whatever the switches.

Version 4 (2026-12-24, user: "when the new modded iso only adds only the lobby
features and the map features and dont remove the other features", "if theres a
multiplayer maps on the iso so leave it") appends u32 zlib size, zlib(add-ons).
An already modded ISO gets add-ons instead of the runs above. An add-on is one
feature with its own code, moved from its usual address into the PSP's system
memory (ADDON_SHIFT). Games never use that memory, so the ISO keeps its own code,
its load size and its whole memory layout: SOLARIS 6 has its own code where this
mod's code goes, and DX Tech's code has fixed addresses in the game's heap, which
a longer program would move. Layout: u32 count, then u32 feature bit, u32 flags,
u32 address, u32 size, code; u32 spots, (u32 address, u32 length, u32 flags,
original bytes, new bytes). Everything is final, the app relocates nothing. If the
ISO changed any spot that is not SPOT_OPTIONAL, it has its own version of that
feature and the whole add-on is left out.
"""
import argparse, hashlib, importlib.util, struct, zlib
from pathlib import Path

ELF_SIZE = 4158144  # ~PSP header elf_size of ULUS10466 EBOOT.BIN
BASE_SHA = "60eb876806e86251"  # prefix, checked in full below once computed
TARGET_SHA = "7278c3b041577db13553f1c9368d24a953ffd59de65982b45b068aaa912b8ff0"


LOAD_ADDRESS = 0x08803000  # file offset = address - LOAD_ADDRESS
# (address, bytes before, bytes after, why). Each must match exactly or the build stops.
EDITS = [
    # The stage build turns on the native Practice combo display (hits, damage) in
    # Ghost Battle and multiplayer. The user asked for it off: the rank overlay's
    # per-frame hook jumps straight to the game's own display-flag check (as retail).
    (0x08C65008, struct.pack("<II", 0x8C420000, 0x10400014),  # lw v0,0(v0); beq v0,zero,+0x14
     struct.pack("<II", 0x08000000 | (0x08C65060 >> 2) & 0x3FFFFFF, 0), "combo display off"),
]


def words(*values):
    return struct.pack("<%dI" % len(values), *values)


# 2026-12-25 (user): Mishima Estate, until now a multiplayer map only, in Practice, and the
# two Practice stages (wall on, wall off) in the multiplayer stage select. All three are the
# game's own maps. Stage numbers: 26 wall on, 27 wall off, 30 Mishima Estate, 40 random.
# The multiplayer list has 8 bytes a line: number, then position twice, previous, next.
MAP_COUNT_OLD, MAP_COUNT_NEW = 21, 23  # maps in the multiplayer list; random is behind them
EDITS += [(at, words(0x24020000 | MAP_COUNT_OLD), words(0x24020000 | MAP_COUNT_NEW), "position of RANDOM")
          for at in (0x08930610, 0x08932498, 0x089324B8, 0x08932594, 0x089334E0, 0x08933F44)]
EDITS += [
    (0x08B9C7DC, words(MAP_COUNT_OLD + 1), words(MAP_COUNT_NEW + 1), "lines in the multiplayer list"),
    (0x08C64800, words(28, 0x01150000), words(28, 0x01170000), "first line: RANDOM is before it"),
    (0x08C648A0, words(20, 0x15131414, 40, 0x00141515, 0, 0, 0, 0),
     words(20, 0x15131414, 26, 0x16141515, 27, 0x17151616, 40, 0x00161717), "practice stages in the multiplayer list"),
    (0x08C6440C, words(0x3C02F01F), words(0x3C02FC1F), "maps multiplayer may load"),
    (0x08C6582C, words(0x2D4B0013), words(0x2D4B0014), "practice list length (search)"),
    (0x08C65854, words(0x2D4B0013), words(0x2D4B0014), "practice list length (next)"),
    (0x08C6587C, words(0x240A0012), words(0x240A0013), "practice list length (previous)"),
    (0x08C65C48, words(20, 0), words(20, 30), "Mishima Estate in the practice list"),
    (0x08C64968, words(0, 0, 0, 0, 0), words(0x08C64B10, 0x08C64B28, 0, 0, 0x08C64B40), "their names"),
    (0x08C64B10, bytes(0x48), b"Practice (Wall On)".ljust(0x18, b"\0") + b"Practice (Wall Off)".ljust(0x18, b"\0") +
     b"Mishima Estate".ljust(0x18, b"\0"), "name texts"),
]


def apply_edits(target):
    for address, before, after, why in EDITS:
        at = address - LOAD_ADDRESS
        if target[at:at + len(before)] != before or len(before) != len(after):
            raise SystemExit(f"{why}: instruction not found where expected")
        target = target[:at] + after + target[at + len(before):]
    return target


# Update 70/71 (2026-11-23, user): the lobby picker of the user's selector build
# (work/build_selector_public.py: vtable 08BC0280 slots 14/15 -> update 08C64000 /
# debug-font draw, data 08C64300, group name getter 08A00774 -> 08C64308) drew
# "L/R: ..." bottom left in the debug font and cycled Public BTLLOBBY + Rooms 01-20.
# Now:
#  - choices: ROLLBACK LOBBY (group ROLLBACK, the default), BTLLOBBY, Room 01-20;
#  - L/R changes it only while BATTLE LOBBY is highlighted on the NETWORK menu;
#  - shown in the game's own title font on BATTLE LOBBY's line, only then:
#    "   BATTLE LOBBY  |  L/R: ROLLBACK LOBBY".
# Update 71 (found live with the debugger on the user's PC): the NETWORK screen
# (vtable 08BC0280) is a graphical menu. Its controller is this+116; this+156
# points at the highlighted entry of the static menu definition (BATTLE LOBBY =
# 08BEB640, id F2; DATA EXCHANGE = 08BEB6A0). Each button is a scene node whose
# +0x70 is its entry; its text label is a child node (class vtable 08BB16E8,
# parent at +4) that draws every frame from the text at +92 (room for ~1000
# bytes, node > 0x460 bytes). The label class's draw (slot 5, 0897BA00) is
# wrapped: for the BATTLE LOBBY label it rewrites the text, then draws as usual.
# (Update 70 used a hidden debug list at this+104, which this screen does not have.)
SEL_BASE, SEL_END = 0x08C64000, 0x08C64400
SEL_DATA = SEL_BASE + 0x300
SEL_GROUP = SEL_DATA + 8
SEL_FLAG = SEL_DATA + 0x18          # 1 while BATTLE LOBBY is highlighted
SEL_BASETEXT = SEL_DATA + 0x20      # "   BATTLE LOBBY"
SEL_ROLLTEXT, SEL_PUBTEXT, SEL_ROOMTEXT = SEL_DATA + 0x30, SEL_DATA + 0x58, SEL_DATA + 0x78
SEL_UPDATE, SEL_INPUT, SEL_VTABLE = 0x08A086EC, 0x088AA658, 0x08BC0280
SEL_EMPTY_DRAW = 0x08A086E4         # original slot 15: jr ra
BATTLE_LOBBY_ENTRY = 0x08BEB640
LABEL_VTABLE, LABEL_DRAW = 0x08BB16E8, 0x0897BA00
BASETEXT = b"   BATTLE LOBBY\0"
ROLLTEXT = b"  |  L/R: ROLLBACK LOBBY\0"
PUBTEXT = b"  |  L/R: BTLLOBBY\0"
ROOMTEXT = b"  |  L/R: ROOM 01 / 20\0"
_R = {'z': 0, 'v0': 2, 'v1': 3, 'a0': 4, 'a1': 5, 'a2': 6, 'a3': 7, 't0': 8, 't1': 9, 't2': 10, 't3': 11, 't4': 12,
      't5': 13, 't6': 14, 't7': 15, 's0': 16, 's1': 17, 'sp': 29, 'ra': 31}


class _Asm:
    def __init__(self, base):
        self.base, self.words, self.labels, self.fix = base, [], {}, []

    @property
    def pc(self):
        return self.base + 4 * len(self.words)

    def emit(self, w): self.words.append(w & 0xFFFFFFFF)
    def label(self, n): self.labels[n] = self.pc
    def i(self, op, rt, rs, imm): self.emit((op << 26) | (_R[rs] << 21) | (_R[rt] << 16) | (imm & 0xFFFF))
    def addiu(self, rt, rs, n): self.i(9, rt, rs, n)
    def lw(self, rt, off, base): self.i(35, rt, base, off)
    def lbu(self, rt, off, base): self.i(36, rt, base, off)
    def sw(self, rt, off, base): self.i(43, rt, base, off)
    def sb(self, rt, off, base): self.i(40, rt, base, off)
    def r3(self, fn, rd, rs, rt): self.emit((_R[rs] << 21) | (_R[rt] << 16) | (_R[rd] << 11) | fn)
    def addu(self, rd, rs, rt): self.r3(33, rd, rs, rt)
    def subu(self, rd, rs, rt): self.r3(35, rd, rs, rt)
    def move(self, rd, rs): self.addu(rd, rs, 'z')
    def li(self, r, v): self.i(15, r, 'z', (v >> 16) & 0xFFFF); self.i(13, r, r, v & 0xFFFF)
    def branch(self, op, rs, rt, label): self.fix.append((len(self.words), label)); self.i(op, rt, rs, 0); self.emit(0)
    def beq(self, rs, rt, label): self.branch(4, rs, rt, label)
    def bne(self, rs, rt, label): self.branch(5, rs, rt, label)
    def jump(self, addr, link=False): self.emit(((3 if link else 2) << 26) | ((addr >> 2) & 0x3FFFFFF)); self.emit(0)

    def done(self):
        for at, label in self.fix:
            self.words[at] |= ((self.labels[label] - (self.base + at * 4 + 4)) // 4) & 0xFFFF
        return struct.pack("<%dI" % len(self.words), *self.words)


def selector_v2(target):
    D = LOAD_ADDRESS
    t = bytearray(target)
    # Only on the expected selector build and game.
    if t[SEL_GROUP - D:SEL_GROUP - D + 8] != b"BTLLOBBY" or struct.unpack_from("<I", t, SEL_VTABLE + 14 * 4 - D)[0] != SEL_BASE:
        raise SystemExit("lobby picker not found where expected")
    if t[0x08A00774 - D:0x08A00780 - D] != bytes.fromhex("c608023c0800e00308434234"):
        raise SystemExit("lobby group getter not found where expected")
    if struct.unpack_from("<I", t, LABEL_VTABLE + 5 * 4 - D)[0] != LABEL_DRAW or \
            t[LABEL_DRAW - D:LABEL_DRAW - D + 4] != bytes.fromhex("d0ffbd27"):
        raise SystemExit("menu text label draw not found where expected")
    digit = ROOMTEXT.index(b"01")
    # Per-frame update of the NETWORK screen (a0 = screen), then the original update.
    a = _Asm(SEL_BASE)
    a.addiu('sp', 'sp', -32); a.sw('ra', 24, 'sp'); a.sw('s0', 16, 'sp'); a.sw('s1', 20, 'sp')
    a.move('s0', 'a0'); a.li('s1', SEL_DATA)
    a.lw('t0', 156, 's0'); a.li('t1', BATTLE_LOBBY_ENTRY); a.addiu('t2', 'z', 0)
    a.bne('t0', 't1', 'flag'); a.addiu('t2', 'z', 1)
    a.label('flag')
    a.sw('t2', 0x18, 's1'); a.beq('t2', 'z', 'exit')
    a.lw('t0', 4, 's1'); a.beq('t0', 'z', 'input'); a.addiu('t0', 't0', -1); a.sw('t0', 4, 's1'); a.beq('z', 'z', 'exit')
    a.label('input')
    a.addiu('a0', 'z', 1); a.jump(SEL_INPUT, True)
    a.i(12, 't0', 'v0', 0x300); a.addiu('t1', 'z', 0x100); a.beq('t0', 't1', 'left')
    a.addiu('t1', 'z', 0x200); a.bne('t0', 't1', 'exit')
    a.lw('t0', 0, 's1'); a.addiu('t0', 't0', 1); a.i(11, 't1', 't0', 22); a.bne('t1', 'z', 'store')
    a.addiu('t0', 'z', 0); a.beq('z', 'z', 'store')
    a.label('left')
    a.lw('t0', 0, 's1'); a.addiu('t0', 't0', -1); a.addiu('t1', 'z', -1); a.bne('t0', 't1', 'store'); a.addiu('t0', 'z', 21)
    a.label('store')
    a.sw('t0', 0, 's1'); a.addiu('t1', 'z', 8); a.sw('t1', 4, 's1')
    a.bne('t0', 'z', 'notroll')
    a.li('t1', int.from_bytes(b"ROLL", "little")); a.sw('t1', 8, 's1')
    a.li('t1', int.from_bytes(b"BACK", "little")); a.sw('t1', 12, 's1'); a.beq('z', 'z', 'exit')
    a.label('notroll')
    a.addiu('t1', 'z', 1); a.bne('t0', 't1', 'room')
    a.li('t1', int.from_bytes(b"BTLL", "little")); a.sw('t1', 8, 's1')
    a.li('t1', int.from_bytes(b"OBBY", "little")); a.sw('t1', 12, 's1'); a.beq('z', 'z', 'exit')
    a.label('room')
    a.addiu('t0', 't0', -1)  # room 1..20
    a.li('t1', int.from_bytes(b"T6RO", "little")); a.sw('t1', 8, 's1')
    a.li('t1', int.from_bytes(b"OM01", "little")); a.sw('t1', 12, 's1')
    a.addiu('t1', 'z', 48)
    a.label('digits')
    a.i(11, 't2', 't0', 10); a.bne('t2', 'z', 'digitsdone'); a.addiu('t0', 't0', -10); a.addiu('t1', 't1', 1); a.beq('z', 'z', 'digits')
    a.label('digitsdone')
    a.addiu('t0', 't0', 48)
    roomtext = SEL_ROOMTEXT - SEL_DATA
    a.sb('t1', 14, 's1'); a.sb('t0', 15, 's1'); a.sb('t1', roomtext + digit, 's1'); a.sb('t0', roomtext + digit + 1, 's1')
    a.label('exit')
    a.move('a0', 's0'); a.lw('s0', 16, 'sp'); a.lw('s1', 20, 'sp'); a.lw('ra', 24, 'sp'); a.addiu('sp', 'sp', 32)
    a.jump(SEL_UPDATE)
    update = a.done()
    # Text label draw wrapper (a0 = label node). Only t registers are used, so the
    # original draw gets every argument (including float registers) unchanged.
    stub_at = (SEL_BASE + len(update) + 15) & ~15
    s = _Asm(stub_at)
    s.lw('t0', 4, 'a0'); s.beq('t0', 'z', 'orig')
    s.lw('t1', 0x70, 't0'); s.li('t2', BATTLE_LOBBY_ENTRY); s.bne('t1', 't2', 'orig')
    # Update 72: every label of the NETWORK menu has that container as parent
    # (DATA EXCHANGE got the text too), so the label must also be BATTLE LOBBY's
    # own: its text starts with "   BATTLE LOBBY" (word aligned at +92).
    for k, word in enumerate((b"   B", b"ATTL", b"E LO")):
        s.lw('t1', 92 + 4 * k, 'a0'); s.li('t2', int.from_bytes(word, "little")); s.bne('t1', 't2', 'orig')
    s.lw('t1', 104, 'a0'); s.li('t2', 0x00FFFFFF); s.r3(36, 't1', 't1', 't2')  # and: "BBY" + next byte
    s.li('t2', int.from_bytes(b"BBY\0", "little")); s.bne('t1', 't2', 'orig')
    s.li('t3', SEL_DATA); s.addiu('t4', 'a0', 92); s.addiu('t5', 't3', SEL_BASETEXT - SEL_DATA)
    s.label('copybase')
    s.lbu('t6', 0, 't5'); s.sb('t6', 0, 't4'); s.addiu('t5', 't5', 1); s.addiu('t4', 't4', 1); s.bne('t6', 'z', 'copybase')
    s.lw('t6', 0x18, 't3'); s.beq('t6', 'z', 'orig')
    s.addiu('t4', 't4', -1)  # back onto the terminator
    s.lw('t7', 0, 't3'); s.addiu('t5', 't3', SEL_ROOMTEXT - SEL_DATA)
    s.addiu('t6', 'z', 1); s.bne('t7', 't6', 'chk0'); s.addiu('t5', 't3', SEL_PUBTEXT - SEL_DATA)
    s.label('chk0')
    s.bne('t7', 'z', 'copysuffix'); s.addiu('t5', 't3', SEL_ROLLTEXT - SEL_DATA)
    s.label('copysuffix')
    s.lbu('t6', 0, 't5'); s.sb('t6', 0, 't4'); s.addiu('t5', 't5', 1); s.addiu('t4', 't4', 1); s.bne('t6', 'z', 'copysuffix')
    s.label('orig')
    s.jump(LABEL_DRAW)
    stub = s.done()
    if stub_at + len(stub) > SEL_DATA:
        raise SystemExit("lobby picker code too large")
    block = bytearray(SEL_END - SEL_BASE)
    block[:len(update)] = update
    block[stub_at - SEL_BASE:stub_at - SEL_BASE + len(stub)] = stub
    data = SEL_DATA - SEL_BASE
    block[data + 8:data + 16] = b"ROLLBACK"  # index 0 = ROLLBACK LOBBY, the default
    for at, text, room in ((SEL_BASETEXT, BASETEXT, 16), (SEL_ROLLTEXT, ROLLTEXT, 40), (SEL_PUBTEXT, PUBTEXT, 32),
                           (SEL_ROOMTEXT, ROOMTEXT, 40)):
        if len(text) > room or at - SEL_BASE + len(text) > len(block):
            raise SystemExit("lobby picker text does not fit")
        block[at - SEL_BASE:at - SEL_BASE + len(text)] = text
    t[SEL_BASE - D:SEL_END - D] = block
    struct.pack_into("<II", t, SEL_VTABLE + 14 * 4 - D, SEL_BASE, SEL_EMPTY_DRAW)  # no debug-font text
    struct.pack_into("<I", t, LABEL_VTABLE + 5 * 4 - D, stub_at)
    return bytes(t)


FEATURE_LOBBY, FEATURE_SELECTOR, FEATURE_STAGES, FEATURE_RANK = 1, 2, 4, 8
# (address, length): where each feature changes the original executable.
SELECTOR_SPOTS = [(SEL_VTABLE + 14 * 4, 4), (LABEL_VTABLE + 5 * 4, 4)]
STAGE_SPOTS = [(0x08930610, 4), (0x08932498, 4), (0x089324B8, 4), (0x08932570, 4), (0x08932594, 4),
               (0x08932F50, 8), (0x089334E0, 4), (0x08933F44, 4), (0x0899C710, 8), (0x08B9C7D8, 8)]
RANK_SPOTS = [(0x0883ADAC, 8), (0x0883AEDC, 8), (0x0892B16C, 8), (0x08970590, 8)]
# The rank overlay took the first two instructions of the stage build's per-frame
# hook (lui/ori v0, 08BFDAF0) and runs them itself; off puts them back.
RANK_HOOK = (0x08C65000, struct.pack("<II", 0x0A319800, 0), struct.pack("<II", 0x3C0208BF, 0x3442DAF0))


def lobby_spots(work):
    import json
    m = json.loads((work / "lobby-system" / "private-lobby-test10-iso-manifest.json").read_text())
    spots = [(int(h["pointer_address"], 16), len(bytes.fromhex(h["before"]))) for h in m["hooks"]]
    for c in m["import_changes"]["changes"]:
        address = c["file_offset"] + LOAD_ADDRESS
        if 0x100 <= c["file_offset"] < ELF_SIZE:  # not the ELF header (load size) or appended code
            spots.append((address, len(bytes.fromhex(c["before"]))))
    return spots


def feature_groups(base, target, work):
    """Feature bit -> [(offset, on bytes, off bytes)], checked to be disjoint."""
    D = LOAD_ADDRESS
    groups = {}
    for bit, spots in ((FEATURE_SELECTOR, SELECTOR_SPOTS), (FEATURE_LOBBY, lobby_spots(work)),
                       (FEATURE_STAGES, STAGE_SPOTS), (FEATURE_RANK, RANK_SPOTS)):
        runs = []
        for address, length in sorted(set(spots)):
            at = address - D
            on, off = target[at:at + length], base[at:at + length]
            if on == off:
                raise SystemExit(f"feature {bit}: {address:08X} is not changed by the mod")
            runs.append((at, on, off))
        groups[bit] = runs
    at = RANK_HOOK[0] - D
    if target[at:at + 8] != RANK_HOOK[1]:
        raise SystemExit("rank overlay per-frame hook not found where expected")
    groups[FEATURE_RANK].append((at, RANK_HOOK[1], RANK_HOOK[2]))
    taken = {}
    for bit, runs in groups.items():
        for at, on, _ in runs:
            for i in range(at, at + len(on)):
                if taken.setdefault(i, bit) != bit:
                    raise SystemExit(f"features {taken[i]} and {bit} overlap at {i + D:08X}")
    return groups


SPOT_OPTIONAL, SPOT_ALWAYS, SPOT_WATCH = 1, 2, 4
RELOC_WORD, RELOC_JUMP, RELOC_LUI = 0, 1, 2
ADDON_STEP = 0x10000
ADDON_SHIFT = -0x00A00000            # a multiple of ADDON_STEP: lower address halves stay the same
ADDON_MOVES_HEAP = 1                 # flag: changes where the game puts its data
LOBBY_BASE, LOBBY_END = 0x08C70000, 0x08C7F128
STAGE_BASE, STAGE_END = 0x08C64400, 0x08C66000
# Call of the game's multiplayer stage selector: an ISO that changed it (SOLARIS 6)
# has its own selector. Only looked at, never written.
STAGE_WATCH = (0x08933A54, 4)
# The stage pools and the main heap that makes room for them.
STAGE_MEMORY = [(0x08B92658, 12), (0x08BDBC4C, 4)]
# Practice stage list (not multiplayer): each is added only where the ISO left the game's code.
PRACTICE_SPOTS = [(0x08933024, 8), (0x08933C80, 8)]
FRAME_HOOK = (0x0891395C, 8)        # rank overlay / combo display only


def word(data, address, base):
    return struct.unpack_from("<I", data, address - base)[0]


def jump_target(w):
    return 0x08000000 | (w & 0x3FFFFFF) << 2 if w >> 26 in (2, 3) else 0


def addresses(blob, base, lo, hi):
    """(address of the lui, value) for each address built by lui + ori/addiu/load/store
    within a few instructions, as compilers and hand written code do."""
    out = []
    for at in range(lo, hi, 4):
        w = word(blob, at, base)
        if w >> 21 != 0x1E0:
            continue
        reg, high = w >> 16 & 31, (w & 0xFFFF) << 16
        for n in range(at + 4, min(hi, at + 68), 4):
            v = word(blob, n, base)
            op, low = v >> 26, v & 0xFFFF
            if (v >> 21 & 31) == reg and (op in (9, 13, 49, 57) or 32 <= op <= 46):
                out.append((at, high + (low if op == 13 else (low ^ 0x8000) - 0x8000)))
            if (op == 15 or op == 0 and (v >> 11 & 31) == reg and v) and (op == 0 or (v >> 16 & 31) == reg):
                break
    return out


def scan_relocations(blob, base, code, pointers):
    """Position dependent words of hand written code: lui+ori pairs, jumps, pointer tables."""
    end, out = base + len(blob), []
    for lo, hi in code:
        for at in range(lo, hi, 4):
            w = word(blob, at, base)
            if base <= jump_target(w) < end:
                out.append((at, RELOC_JUMP))
            elif w >> 26 == 15:
                n = word(blob, at + 4, base)
                if n >> 26 == 13 and (n >> 21 & 31) == (w >> 16 & 31) and base <= ((w & 0xFFFF) << 16 | n & 0xFFFF) < end:
                    out.append((at, RELOC_LUI))
                elif (w & 0xFFFF) << 16 == base & 0xFFFF0000:
                    raise SystemExit(f"unpaired lui at {at:08X}")
    for lo, hi in pointers:
        out += [(at, RELOC_WORD) for at in range(lo, hi, 4) if base <= word(blob, at, base) < end]
    return out


def lobby_relocations(blob, native, linker):
    """Links the lobby controller at two addresses: the words that differ are the relocations."""
    import re, subprocess, tempfile
    script = (native / "native_adapter.ld").read_text()
    objects = re.search(r"\('native_adapter',\[(.*?)\]\)", (native / "build_target.py").read_text(), re.S).group(1)
    objects = [str(native / o) for o in re.findall(r"'([^']+)'", objects)]
    images = []
    with tempfile.TemporaryDirectory() as folder:
        for shift in (0, ADDON_STEP):
            moved = re.sub(r"0x08C7[0-9A-F]{4}", lambda m: f"0x{int(m.group(), 16) + shift:08X}", script)
            ld, elf = Path(folder) / "link.ld", Path(folder) / "out.elf"
            ld.write_text(moved)
            subprocess.run([str(linker), "-m", "elf32ltsmip", "--build-id=none", "-T", str(ld), "-o", str(elf), *objects], check=True)
            data = elf.read_bytes()
            image = bytearray(LOBBY_END - LOBBY_BASE)
            shoff, = struct.unpack_from("<I", data, 32)
            size, count = struct.unpack_from("<2H", data, 46)
            for i in range(count):
                s = struct.unpack_from("<10I", data, shoff + i * size)
                if s[2] & 2 and s[5] and s[1] != 8:
                    at = s[3] - LOBBY_BASE - shift
                    image[at:at + s[5]] = data[s[4]:s[4] + s[5]]
            images.append(bytes(image))
    stubs = 0x08C7F000 - LOBBY_BASE  # import stubs and ids: constants, not part of the link
    if images[0][:stubs] != blob[:stubs]:
        raise SystemExit("the lobby link does not rebuild the shipped lobby code")
    out = []
    for at in range(0, stubs, 4):
        a, b = struct.unpack_from("<I", images[0], at)[0], struct.unpack_from("<I", images[1], at)[0]
        if a == b:
            continue
        if b - a == ADDON_STEP:
            kind = RELOC_WORD
        elif a >> 26 in (2, 3) and b - a == ADDON_STEP >> 2:
            kind = RELOC_JUMP
        elif a >> 26 == 15 and b - a == ADDON_STEP >> 16:
            kind = RELOC_LUI
        else:
            raise SystemExit(f"unknown relocation at {LOBBY_BASE + at:08X}")
        out.append((LOBBY_BASE + at, kind))
    # The controller calls its import stubs (08C7F000...) by number, which linking elsewhere
    # does not change: add those, then make sure nothing is left that points at the old place.
    found = {at for at, _ in out}
    fixed = {at for at, value in addresses(blob, LOBBY_BASE, LOBBY_BASE, LOBBY_BASE + stubs)
             if 0x08C7F000 <= value < LOBBY_END and at not in found}
    out += [(at, RELOC_LUI) for at in fixed]
    print(f"lobby: {len(fixed)} fixed references to its import stubs")
    return out


def move(data, base, relocations):
    """Relocates `data` (at `base`) for ADDON_SHIFT."""
    data = bytearray(data)
    for at, kind in relocations:
        w = word(data, at, base)
        if kind == RELOC_WORD:
            w += ADDON_SHIFT
        elif kind == RELOC_JUMP:
            w = w & 0xFC000000 | w + (ADDON_SHIFT >> 2) & 0x3FFFFFF
        else:
            w = w & 0xFFFF0000 | w + (ADDON_SHIFT >> 16) & 0xFFFF
        struct.pack_into("<I", data, at - base, w)
    return bytes(data)


def check_moved(blob, start, code_end, name):
    """No address in the moved code may still point at the mod's usual place, its own or another add-on's."""
    moved, old = start + ADDON_SHIFT, range(SEL_BASE, LOBBY_END)
    left = [(at, v) for at, v in addresses(blob, moved, moved, code_end + ADDON_SHIFT) if v in old]
    for at in range(moved, moved + len(blob), 4):
        w = word(blob, at, moved)
        if w in old or at < code_end + ADDON_SHIFT and jump_target(w) in old:
            left.append((at, w))
    if left:
        raise SystemExit(f"{name}: still points at its old place: " + ", ".join(f"{a:08X}->{v:08X}" for a, v in left[:8]))


def build_addons(base, target, work, linker):
    D = LOAD_ADDRESS
    cut = lambda data, lo, hi: bytes(data[lo - D:hi - D])
    stage_blob = bytearray(cut(target, STAGE_BASE, STAGE_END))
    # The rank overlay / combo display hook sits in the middle; nothing here uses it.
    stage_blob[0x08C65000 - STAGE_BASE:0x08C65800 - STAGE_BASE] = bytes(0x800)
    stage_blob = bytes(stage_blob)
    lobby_blob = cut(target, LOBBY_BASE, LOBBY_END)
    selector_blob = cut(target, SEL_BASE, SEL_END)
    lobby = [(a, n, 0) for a, n in lobby_spots(work)]
    addons = [
        (FEATURE_LOBBY, LOBBY_BASE, lobby_blob, lobby_relocations(lobby_blob, work / "lobby-system" / "native", linker), lobby),
        (FEATURE_SELECTOR, SEL_BASE, selector_blob, scan_relocations(selector_blob, SEL_BASE, [(SEL_BASE, SEL_DATA)], []),
         # The group getter: every player starts in ROLLBACK LOBBY, with or without the picker.
         [(a, n, 0) for a, n in SELECTOR_SPOTS] + [(0x08A00774, 12, SPOT_ALWAYS)]),
        (FEATURE_STAGES, STAGE_BASE, stage_blob,
         scan_relocations(stage_blob, STAGE_BASE, [(STAGE_BASE, 0x08C64800), (0x08C65800, 0x08C65C00)], [(0x08C64800, 0x08C65000)]),
         [(a, n, 0) for a, n in STAGE_SPOTS + STAGE_MEMORY] + [(*STAGE_WATCH, SPOT_WATCH)] +
         [(a, n, SPOT_OPTIONAL) for a, n in PRACTICE_SPOTS]),
    ]
    # Every change of the mod belongs to one add-on, or to the rank overlay, which modded ISOs do not get.
    covered = {i for a, n in RANK_SPOTS + [FRAME_HOOK, (D + 68, 8)] for i in range(a, a + n)}
    out = struct.pack("<I", len(addons))
    for feature, start, blob, relocations, spots in addons:
        end = start + len(blob)
        body = b""
        for a, n, flags in sorted(set(spots)):
            lo, hi = a & ~3, (a + n + 3) & ~3
            before, after = cut(base, lo, hi), cut(target, lo, hi)
            if (before == after) != bool(flags & SPOT_WATCH):
                raise SystemExit(f"feature {feature}: unexpected bytes at {a:08X}")
            covered.update(range(lo, hi))
            moved = []
            for at in range(lo, hi, 4):
                w = word(after, at, lo)
                if start <= jump_target(w) < end:
                    moved.append((at, RELOC_JUMP))
                elif start <= w < end:
                    moved.append((at, RELOC_WORD))
                elif w >> 26 == 15 and (w & 0xFFFF) << 16 == start & 0xFFFF0000:
                    moved.append((at, RELOC_LUI))
            body += struct.pack("<III", lo, hi - lo, flags) + before + move(after, lo, moved)
        moved_blob = move(blob, start, relocations)
        code_end = {FEATURE_LOBBY: 0x08C7AE20, FEATURE_SELECTOR: SEL_DATA, FEATURE_STAGES: 0x08C65C00}[feature]
        check_moved(moved_blob, start, code_end, f"feature {feature}")
        flags = ADDON_MOVES_HEAP if feature == FEATURE_STAGES else 0
        out += struct.pack("<IIII", feature, flags, start + ADDON_SHIFT, len(blob)) + moved_blob
        out += struct.pack("<I", len(set(spots))) + body
        print(f"add-on {feature}: {len(blob)} bytes at {start + ADDON_SHIFT:08X}, {len(relocations)} relocations, {len(set(spots))} spots")
    for i in range(len(base)):
        if base[i] != target[i] and i + D not in covered:
            raise SystemExit(f"change at {i + D:08X} belongs to no add-on")
    packed = zlib.compress(out, 9)
    return struct.pack("<I", len(packed)) + packed


def pack_features(groups):
    out = struct.pack("<I", len(groups))
    for bit in (FEATURE_SELECTOR, FEATURE_LOBBY, FEATURE_STAGES, FEATURE_RANK):
        runs = groups[bit]
        body = struct.pack("<I", len(runs)) + b"".join(struct.pack("<II", at, len(on)) + on + off for at, on, off in runs)
        packed = zlib.compress(body, 9)
        out += struct.pack("<II", bit, len(packed)) + packed
    return out


def switch_off(asset, executable, disabled):
    """What the app does after applying the mod: switched-off features go back to the original."""
    packed_size, = struct.unpack_from("<I", asset, 80)
    rpacked_size, = struct.unpack_from("<I", asset, 84 + packed_size)
    at = 88 + packed_size + rpacked_size
    count, = struct.unpack_from("<I", asset, at)
    at += 4
    out = bytearray(executable)
    for _ in range(count):
        bit, size = struct.unpack_from("<II", asset, at)
        body = zlib.decompress(asset[at + 8:at + 8 + size])
        at += 8 + size
        if not disabled & bit:
            continue
        n, = struct.unpack_from("<I", body, 0)
        p = 4
        for _ in range(n):
            offset, length = struct.unpack_from("<II", body, p)
            on, off = body[p + 8:p + 8 + length], body[p + 8 + length:p + 8 + 2 * length]
            p += 8 + 2 * length
            if out[offset:offset + length] == on:
                out[offset:offset + length] = off
    assert at <= len(asset)  # version 4 has the add-ons behind the groups
    return bytes(out)


def runs_between(base, target):
    runs, i, n = [], 0, len(target)
    while i < n:
        if i < len(base) and base[i] == target[i]:
            i += 1
            continue
        j = i
        # Merge runs separated by fewer than 16 equal bytes (smaller run table).
        while j < n and (j >= len(base) or target[j:j + 16] != base[j:j + 16]):
            j += 1
        runs.append((i, target[i:j]))
        i = j
    return runs


SECTOR = 2048


def iso_eboot(path):
    """PSP_GAME/SYSDIR/EBOOT.BIN from an ISO, or the file itself if it is not an ISO."""
    data = path.read_bytes() if path.stat().st_size < 64 * 1024 * 1024 else None
    if data is not None and data[:4] == b"\x7fELF":
        return data
    with path.open("rb") as f:
        def entries(lba, size):
            f.seek(lba * SECTOR)
            raw, at, out = f.read(size), 0, {}
            while at < len(raw):
                n = raw[at]
                if n == 0:
                    at = (at // SECTOR + 1) * SECTOR
                    continue
                rec = raw[at:at + n]
                out[rec[33:33 + rec[32]].decode("latin1").split(";")[0].upper()] = struct.unpack_from("<I4xI", rec, 2)
                at += n
            return out
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        if pvd[1:6] != b"CD001":
            raise SystemExit(f"{path}: not an ISO or ELF")
        lba, size = struct.unpack_from("<I4xI", pvd, 156 + 2)
        for part in ("PSP_GAME", "SYSDIR", "EBOOT.BIN"):
            lba, size = entries(lba, size)[part]
        f.seek(lba * SECTOR)
        return f.read(size)


def restore_runs(base, sources):
    """Original bytes wherever any source differs from the base (word aligned, small gaps merged)."""
    changed = bytearray(len(base))
    for src in sources:
        n = min(len(src), len(base))
        for block in range(0, n, 4096):
            end = min(n, block + 4096)
            if src[block:end] == base[block:end]:
                continue
            for i in range(block, end):
                if src[i] != base[i]:
                    changed[i] = 1
    runs, i, n = [], 0, len(base)
    while i < n:
        if not changed[i]:
            i += 1
            continue
        start = i & ~3
        j = i
        while j < n and (changed[j] or any(changed[j:j + 16])):
            j += 1
        end = min(n, (j + 3) & ~3)
        if runs and start <= runs[-1][0] + len(runs[-1][1]):
            s0 = runs[-1][0]
            runs[-1] = (s0, base[s0:end])
        else:
            runs.append((start, base[start:end]))
        i = end
    return runs


def pack_runs(runs):
    return zlib.compress(struct.pack("<I", len(runs)) + b"".join(struct.pack("<II", o, len(d)) + d for o, d in runs), 9)


def unpack_runs(packed):
    body = zlib.decompress(packed)
    count, = struct.unpack_from("<I", body, 0)
    at, runs = 4, []
    for _ in range(count):
        offset, length = struct.unpack_from("<II", body, at)
        at += 8
        runs.append((offset, body[at:at + length]))
        at += length
    return runs


def restore(asset, executable):
    """What the app does with a modded executable: put the original bytes back."""
    base_size, = struct.unpack_from("<I", asset, 8)
    packed_size, = struct.unpack_from("<I", asset, 80)
    rpacked_size, = struct.unpack_from("<I", asset, 84 + packed_size)
    out = bytearray(executable[:base_size])
    for offset, data in unpack_runs(asset[88 + packed_size:88 + packed_size + rpacked_size]):
        out[offset:offset + len(data)] = data
    return bytes(out) if hashlib.sha256(out).digest() == asset[12:44] else None


def apply(asset, base):
    assert asset[:4] == b"T6MD" and struct.unpack_from("<I", asset, 4)[0] in (1, 2, 3, 4)
    base_size, = struct.unpack_from("<I", asset, 8)
    assert len(base) == base_size and hashlib.sha256(base).digest() == asset[12:44]
    target_size, = struct.unpack_from("<I", asset, 44)
    packed_size, = struct.unpack_from("<I", asset, 80)
    body = zlib.decompress(asset[84:84 + packed_size])
    out = bytearray(base[:target_size].ljust(target_size, b"\0"))
    count, = struct.unpack_from("<I", body, 0)
    at = 4
    for _ in range(count):
        offset, length = struct.unpack_from("<II", body, at)
        at += 8
        out[offset:offset + length] = body[at:at + length]
        at += length
    assert hashlib.sha256(out).digest() == asset[48:80]
    return bytes(out)


def check_features(asset, base, target, groups):
    """Every switch combination gives the target with exactly those spots put back."""
    for disabled in range(16):
        expected = bytearray(target)
        for bit, runs in groups.items():
            if disabled & bit:
                for at, on, off in runs:
                    expected[at:at + len(off)] = off
        if switch_off(asset, apply(asset, base), disabled) != bytes(expected):
            raise SystemExit(f"feature self-check failed for switches-off mask {disabled}")
    if switch_off(asset, apply(asset, base), 15)[:len(base)] == base:
        raise SystemExit("all switches off should keep the combo display edit and stage memory budget")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("base", type=Path)
    p.add_argument("builder", type=Path)
    p.add_argument("work", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--restore-from", type=Path, nargs="*", default=[],
                   help="modded ISOs (or their EBOOT.BIN) whose changes the app may undo")
    p.add_argument("--upgrade", type=Path,
                   help="an older asset: keep its restore section, rebuild the rest")
    p.add_argument("--linker", type=Path, required=True, help="ld.lld.exe that links the lobby controller")
    a = p.parse_args()
    base = a.base.read_bytes()[:ELF_SIZE]
    if not hashlib.sha256(base).hexdigest().startswith(BASE_SHA):
        raise SystemExit("base is not the original ULUS10466 executable")
    spec = importlib.util.spec_from_file_location("build_lobby_iso", a.builder)
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)
    target, stages, hooks = builder.combine_executables(a.work)
    if hashlib.sha256(target).hexdigest() != TARGET_SHA:
        raise SystemExit("builder output is not the expected lobby + rank + stages executable")
    target = apply_edits(target)
    target = selector_v2(target)  # Update 70
    groups = feature_groups(base, target, a.work)
    tail = pack_features(groups) + build_addons(base, target, a.work, a.linker)
    runs = runs_between(base, target)
    packed = pack_runs(runs)
    head = (b"T6MD" + struct.pack("<II", 4, len(base)) + hashlib.sha256(base).digest() +
            struct.pack("<I", len(target)) + hashlib.sha256(target).digest() + struct.pack("<I", len(packed)) + packed)
    if a.upgrade:
        old = a.upgrade.read_bytes()
        packed_size, = struct.unpack_from("<I", old, 80)
        rpacked_size, = struct.unpack_from("<I", old, 84 + packed_size)
        asset = head + old[84 + packed_size:88 + packed_size + rpacked_size] + tail
        # The old restore section must also undo what is new in this target.
        if apply(asset, base) != target or restore(asset, target) != base:
            raise SystemExit("--upgrade: the restore section does not cover this target")
        check_features(asset, base, target, groups)
        a.output.write_bytes(asset)
        print(f"{a.output}: {len(asset)} bytes, version 4, feature runs " +
              ", ".join(f"{bit}:{len(r)}" for bit, r in groups.items()))
        return
    # The app's own result and the user's modded ISOs can all be put back to the original.
    sources = [("this mod", target)] + [(str(p), iso_eboot(p)) for p in a.restore_from]
    rruns = restore_runs(base, [s for _, s in sources])
    rpacked = pack_runs(rruns)
    asset = head + struct.pack("<I", len(rpacked)) + rpacked + tail
    if apply(asset, base) != target:  # self-check: the asset rebuilds the target exactly
        raise SystemExit("self-check failed")
    for name, src in sources:
        restored = restore(asset, src)
        if restored is None or apply(asset, restored) != target:
            raise SystemExit(f"restore self-check failed for {name}")
    check_features(asset, base, target, groups)
    print(f"restore: {len(rruns)} runs, {sum(len(d) for _, d in rruns)} original bytes, from {len(sources)} executables")
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_bytes(asset)
    changed = sum(len(d) for o, d in runs if o < len(base))
    print(f"{a.output}: {len(asset)} bytes, {len(runs)} runs, {changed} bytes changed inside the original, "
          f"{len(target) - len(base)} appended, stages {stages}, lobby hooks {hooks}")


if __name__ == "__main__":
    main()
