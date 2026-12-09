#!/usr/bin/env python3
"""
Self-contained Z-Machine v3 bytecode assembler that generates `src/util/StarterZ3Story.h`:
a genuine, standards-compliant Infocom v3 `.z3` story ("Don't Panic!") seeded into
`/games/Dont Panic.z3` so users can play Interactive Fiction immediately out of the box
(and drop `hhgg.z3` / `hhgg.z5` / `zork1.z3` into `/games/` anytime).
"""

from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
OUT_HEADER = REPO_ROOT / "src" / "util" / "StarterZ3Story.h"

A0 = "abcdefghijklmnopqrstuvwxyz"
A1 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
A2 = " \n0123456789.,!?_#'\"/\\-:()"


def encode_zstring(text: str) -> bytes:
    zchars: list[int] = []
    for ch in text:
        if ch == " ":
            zchars.append(0)
        elif ch in A0:
            zchars.append(A0.index(ch) + 6)
        elif ch in A1:
            zchars.append(4)
            zchars.append(A1.index(ch) + 6)
        elif ch in A2:
            zchars.append(5)
            zchars.append(A2.index(ch) + 6)
        else:
            code = ord(ch) & 0x7F
            zchars.extend([5, 6, (code >> 5) & 0x1F, code & 0x1F])
    if not zchars:
        zchars = [5, 5, 5]
    while len(zchars) % 3 != 0:
        zchars.append(5)
    out = bytearray()
    for i in range(0, len(zchars), 3):
        w = (zchars[i] << 10) | (zchars[i + 1] << 5) | zchars[i + 2]
        if i + 3 == len(zchars):
            w |= 0x8000
        out += w.to_bytes(2, "big")
    return bytes(out)


def encode_dict_word_v3(word: str) -> bytes:
    zchars: list[int] = []
    for ch in word.lower():
        if len(zchars) >= 6:
            break
        if ch in A0:
            zchars.append(A0.index(ch) + 6)
        elif ch in A2[2:]:
            if len(zchars) + 2 <= 6:
                zchars.extend([5, A2.index(ch) + 6])
    while len(zchars) < 6:
        zchars.append(5)
    w0 = (zchars[0] << 10) | (zchars[1] << 5) | zchars[2]
    w1 = 0x8000 | (zchars[3] << 10) | (zchars[4] << 5) | zchars[5]
    return w0.to_bytes(2, "big") + w1.to_bytes(2, "big")


class Z3Asm:
    def __init__(self) -> None:
        self.code = bytearray()
        self.labels: dict[str, int] = {}
        self.fixups: list[tuple[int, str, str]] = []  # (offset, label, kind: 'branch'|'jump'|'call')

    def label(self, name: str) -> None:
        self.labels[name] = len(self.code)

    def emit(self, b: bytes) -> None:
        self.code += b

    def align_even(self) -> None:
        if len(self.code) % 2:
            self.code.append(0)

    def print_str(self, s: str) -> None:
        self.emit(b"\xB2" + encode_zstring(s))  # 0OP:2 print

    def new_line(self) -> None:
        self.emit(b"\xBB")  # 0OP:11 new_line

    def print_num_var(self, var: int) -> None:
        self.emit(bytes([0xE6, 0xBF, var]))  # VAR:6 print_num (var)

    def print_obj_var(self, var: int) -> None:
        self.emit(bytes([0xAA, var]))  # 1OP:10 print_obj (var)

    def store_var_const(self, var: int, val: int) -> None:
        # 2OP:13 store (small const var, large/small const val)
        if 0 <= val <= 255:
            self.emit(bytes([0x0D, var, val]))
        else:
            self.emit(bytes([0xCD, 0x4F, var]) + (val & 0xFFFF).to_bytes(2, "big"))

    def add_var_const(self, var: int, delta: int, dest: int) -> None:
        # 2OP:20 add (var, small const) -> dest
        self.emit(bytes([0x54, var, delta & 0xFF, dest]))

    def inc_var(self, var: int) -> None:
        self.emit(bytes([0x95, var]))  # 1OP:5 inc (small const var)

    def insert_obj(self, obj: int, dest: int) -> None:
        self.emit(bytes([0x0E, obj, dest]))  # 2OP:14 insert_obj

    def loadw(self, base: int, idx: int, dest: int) -> None:
        # 2OP:15 loadw (large const base, small const idx) -> dest
        self.emit(bytes([0xCF, 0x1F]) + base.to_bytes(2, "big") + bytes([idx, dest]))

    def loadb(self, base: int, idx: int, dest: int) -> None:
        # 2OP:16 loadb (large const base, small const idx) -> dest
        self.emit(bytes([0xD0, 0x1F]) + base.to_bytes(2, "big") + bytes([idx, dest]))

    def sread(self, text_buf: int, parse_buf: int) -> None:
        # VAR:4 sread (large const text_buf, large const parse_buf)
        self.emit(bytes([0xE4, 0x0F]) + text_buf.to_bytes(2, "big") + parse_buf.to_bytes(2, "big"))

    def branch_patch(self, label: str, on_true: bool = True) -> None:
        off = len(self.code)
        self.emit(bytes([0x80 if on_true else 0x00, 0x00]))
        self.fixups.append((off, label, "branch_t" if on_true else "branch_f"))

    def jump(self, label: str) -> None:
        # 1OP:12 jump (large const signed offset)
        self.emit(b"\x8C")
        off = len(self.code)
        self.emit(b"\x00\x00")
        self.fixups.append((off, label, "jump"))

    def je_var_consts(self, var: int, vals: list[int], label: str, on_true: bool = True) -> None:
        # VAR-form 2OP:1 je supporting up to 3 comparison constants!
        assert 1 <= len(vals) <= 3
        types = [0x02]  # operand 0 = var
        op_bytes = bytearray([var])
        for v in vals:
            if 0 <= v <= 255:
                types.append(0x01)
                op_bytes.append(v)
            else:
                types.append(0x00)
                op_bytes += (v & 0xFFFF).to_bytes(2, "big")
        while len(types) < 4:
            types.append(0x03)
        tb = (types[0] << 6) | (types[1] << 4) | (types[2] << 2) | types[3]
        self.emit(bytes([0xC1, tb]) + bytes(op_bytes))
        self.branch_patch(label, on_true)

    def jin_const(self, obj: int, parent: int, label: str, on_true: bool = True) -> None:
        # 2OP:6 jin (small const obj, small const parent)
        self.emit(bytes([0x06, obj, parent]))
        self.branch_patch(label, on_true)

    def save_branch(self, label: str) -> None:
        self.emit(b"\xB5")  # 0OP:5 save
        self.branch_patch(label, True)

    def restore_branch(self, label: str) -> None:
        self.emit(b"\xB6")  # 0OP:6 restore
        self.branch_patch(label, True)

    def call_0(self, routine_label: str) -> None:
        # VAR:0 call (large const packed addr) -> discard to var 0 then pop
        self.emit(b"\xE0\x3F")
        off = len(self.code)
        self.emit(b"\x00\x00")
        self.emit(b"\x00")  # store to stack
        self.emit(b"\xB9")  # pop
        self.fixups.append((off, routine_label, "call"))

    def rtrue(self) -> None:
        self.emit(b"\xB0")

    def quit(self) -> None:
        self.emit(b"\xBA")

    def resolve(self, code_base: int) -> bytes:
        buf = bytearray(self.code)
        for off, lbl, kind in self.fixups:
            target = self.labels[lbl]
            if kind in ("branch_t", "branch_f"):
                # Branch offset is relative to byte AFTER the 2-byte branch field
                rel = target - (off + 2) + 2
                assert -8192 <= rel <= 8191, f"Branch {lbl} out of range: {rel}"
                raw = rel & 0x3FFF
                hi = ((raw >> 8) & 0x3F) | (0x80 if kind == "branch_t" else 0x00)
                lo = raw & 0xFF
                buf[off] = hi
                buf[off + 1] = lo
            elif kind == "jump":
                rel = target - (off + 2) + 2
                raw = rel & 0xFFFF
                buf[off] = (raw >> 8) & 0xFF
                buf[off + 1] = raw & 0xFF
            elif kind == "call":
                abs_addr = code_base + target
                assert abs_addr % 2 == 0
                packed = abs_addr // 2
                buf[off] = (packed >> 8) & 0xFF
                buf[off + 1] = packed & 0xFF
        return bytes(buf)


def build_dont_panic_z3() -> bytes:
    # Memory map:
    # 0x0000 - 0x003F : Header (64 B)
    # 0x0040 - 0x00FF : Abbreviations (empty) + Text/Parse input buffers
    # 0x0100 - 0x02DF : Globals (480 B, G0=0x0100 room, G1=0x0102 score, G2=0x0104 turns, G3=0x0106 light)
    # 0x02E0 - 0x03FF : Object Table (62 B defaults + 7 objects x 9 B + short names)
    # 0x0400 - 0x04FF : Static memory start + Dictionary (sorted v3 entries!)
    # 0x0500+         : High memory routines & main loop

    TEXT_BUF = 0x0050   # [maxLen=60, text..., 0]
    PARSE_BUF = 0x00A0  # [maxTok=8, count, (wordAddr, len, pos)...]
    GLOBALS_ADDR = 0x0100
    OBJ_TABLE_ADDR = 0x02E0
    STATIC_MEM = 0x0400
    DICT_ADDR = 0x0400
    CODE_BASE = 0x0500

    # Global variables (var numbers 16..23)
    G_ROOM = 16
    G_SCORE = 17
    G_TURNS = 18
    G_LIGHT = 19
    G_W1 = 20
    G_W2 = 21
    G_NTOK = 22

    # Objects (1-indexed)
    OBJ_BEDROOM = 1
    OBJ_LAWN = 2
    OBJ_PUB = 3
    OBJ_SHIP = 4
    OBJ_PLAYER = 5
    OBJ_TOWEL = 6
    OBJ_GUIDE = 7

    obj_names = {
        OBJ_BEDROOM: "Dark Bedroom",
        OBJ_LAWN: "Front Lawn",
        OBJ_PUB: "The Horse & Groom Pub",
        OBJ_SHIP: "Heart of Gold",
        OBJ_PLAYER: "Arthur",
        OBJ_TOWEL: "towel",
        OBJ_GUIDE: "Guide",
    }
    # Initial parent/sibling/child links:
    # Bedroom contains Towel (6) -> sibling Guide (7)
    obj_tree = {
        OBJ_BEDROOM: (0, 0, OBJ_TOWEL),
        OBJ_LAWN: (0, 0, 0),
        OBJ_PUB: (0, 0, 0),
        OBJ_SHIP: (0, 0, 0),
        OBJ_PLAYER: (0, 0, 0),
        OBJ_TOWEL: (OBJ_BEDROOM, OBJ_GUIDE, 0),
        OBJ_GUIDE: (OBJ_BEDROOM, 0, 0),
    }

    # Dictionary words (MUST be sorted by encoded 4-byte Z-string key!)
    words = [
        "e", "east", "examine", "get", "guide", "help", "hitch", "i", "inv", "inventory",
        "l", "light", "look", "n", "north", "on", "quit", "read", "restore", "s", "save",
        "south", "take", "towel", "turn", "w", "wait", "west", "x",
    ]
    encoded_words = sorted([(encode_dict_word_v3(w), w) for w in words], key=lambda x: x[0])

    # Build dictionary table at DICT_ADDR
    dict_bytes = bytearray()
    dict_bytes.append(3)          # 3 separators: . , "
    dict_bytes += b'.,"'
    ENTRY_LEN = 7                 # 4 bytes Z-word + 3 data bytes
    dict_bytes.append(ENTRY_LEN)
    dict_bytes += len(encoded_words).to_bytes(2, "big")
    word_addr: dict[str, int] = {}
    for enc, w in encoded_words:
        word_addr[w] = DICT_ADDR + len(dict_bytes)
        dict_bytes += enc + b"\x00\x00\x00"
    assert DICT_ADDR + len(dict_bytes) <= CODE_BASE

    # Assemble Z-Machine v3 program at CODE_BASE
    asm = Z3Asm()

    # Main entry point (no routine header at initPc in Z-Machine v3!)
    asm.store_var_const(G_ROOM, OBJ_BEDROOM)
    asm.store_var_const(G_SCORE, 0)
    asm.store_var_const(G_TURNS, 0)
    asm.store_var_const(G_LIGHT, 0)

    asm.print_str("DON'T PANIC!\n")
    asm.print_str("A Pocket Hitchhiker Mini-Adventure (CrossInk Z-Machine v3)\n")
    asm.print_str("Tip: Drop full .z3/.z5 stories (like hhgg.z3) into /games/ on your SD card!\n\n")
    asm.call_0("r_describe")

    # Main command loop
    asm.label("main_loop")
    asm.print_str("\n> ")
    asm.sread(TEXT_BUF, PARSE_BUF)
    asm.inc_var(G_TURNS)

    # Read token count, word1, word2
    asm.loadb(PARSE_BUF, 1, G_NTOK)
    asm.je_var_consts(G_NTOK, [0], "cmd_empty")
    asm.loadw(PARSE_BUF, 1, G_W1)  # bytes 2..3
    asm.loadw(PARSE_BUF, 3, G_W2)  # bytes 6..7

    # LOOK
    asm.je_var_consts(G_W1, [word_addr["look"], word_addr["l"]], "cmd_look")
    # INVENTORY
    asm.je_var_consts(G_W1, [word_addr["inventory"], word_addr["inv"], word_addr["i"]], "cmd_inv")
    # LIGHT / TURN ON
    asm.je_var_consts(G_W1, [word_addr["light"], word_addr["turn"]], "cmd_light")
    # TAKE / GET
    asm.je_var_consts(G_W1, [word_addr["take"], word_addr["get"]], "cmd_take")
    # EXAMINE / READ
    asm.je_var_consts(G_W1, [word_addr["examine"], word_addr["read"], word_addr["x"]], "cmd_exam")
    # DIRECTIONS
    asm.je_var_consts(G_W1, [word_addr["s"], word_addr["south"]], "cmd_south")
    asm.je_var_consts(G_W1, [word_addr["n"], word_addr["north"]], "cmd_north")
    asm.je_var_consts(G_W1, [word_addr["e"], word_addr["east"]], "cmd_east")
    asm.je_var_consts(G_W1, [word_addr["w"], word_addr["west"]], "cmd_west")
    # HITCH
    asm.je_var_consts(G_W1, [word_addr["hitch"]], "cmd_hitch")
    # WAIT / HELP / SAVE / RESTORE / QUIT
    asm.je_var_consts(G_W1, [word_addr["wait"]], "cmd_wait")
    asm.je_var_consts(G_W1, [word_addr["help"]], "cmd_help")
    asm.je_var_consts(G_W1, [word_addr["save"]], "cmd_save")
    asm.je_var_consts(G_W1, [word_addr["restore"]], "cmd_restore")
    asm.je_var_consts(G_W1, [word_addr["quit"]], "cmd_quit")

    asm.print_str("That doesn't seem to help right now. Try: look, light, take towel, read guide, south, east, hitch, or help.\n")
    asm.jump("main_loop")

    asm.label("cmd_empty")
    asm.print_str("Time passes quietly.\n")
    asm.jump("main_loop")

    asm.label("cmd_look")
    asm.call_0("r_describe")
    asm.jump("main_loop")

    # INVENTORY
    asm.label("cmd_inv")
    asm.print_str("You are carrying:\n")
    asm.jin_const(OBJ_TOWEL, OBJ_PLAYER, "inv_has_towel")
    asm.jump("inv_chk_guide")
    asm.label("inv_has_towel")
    asm.print_str(" - A trusty striped towel (essential for interstellar travel)\n")
    asm.label("inv_chk_guide")
    asm.jin_const(OBJ_GUIDE, OBJ_PLAYER, "inv_has_guide")
    asm.jump("inv_chk_none")
    asm.label("inv_has_guide")
    asm.print_str(" - The Hitchhiker's Guide (large friendly letters: DON'T PANIC)\n")
    asm.label("inv_chk_none")
    asm.jin_const(OBJ_TOWEL, OBJ_PLAYER, "main_loop")
    asm.jin_const(OBJ_GUIDE, OBJ_PLAYER, "main_loop")
    asm.print_str(" - Lint and a splitting Thursday-morning headache.\n")
    asm.jump("main_loop")

    # LIGHT
    asm.label("cmd_light")
    asm.je_var_consts(G_ROOM, [OBJ_BEDROOM], "light_in_bed")
    asm.print_str("It is already bright enough here.\n")
    asm.jump("main_loop")
    asm.label("light_in_bed")
    asm.je_var_consts(G_LIGHT, [1], "light_already")
    asm.store_var_const(G_LIGHT, 1)
    asm.add_var_const(G_SCORE, 10, G_SCORE)
    asm.print_str("Click! Warm light floods your bedroom. Your score just went up by 10!\n")
    asm.call_0("r_describe")
    asm.jump("main_loop")
    asm.label("light_already")
    asm.print_str("The bedroom light is already on.\n")
    asm.jump("main_loop")

    # TAKE
    asm.label("cmd_take")
    asm.je_var_consts(G_W2, [word_addr["towel"]], "take_towel")
    asm.je_var_consts(G_W2, [word_addr["guide"]], "take_guide")
    asm.print_str("Take what? Try 'take towel' or 'take guide'.\n")
    asm.jump("main_loop")

    asm.label("take_towel")
    asm.jin_const(OBJ_TOWEL, OBJ_PLAYER, "already_have")
    asm.je_var_consts(G_ROOM, [OBJ_BEDROOM], "take_towel_room_ok")
    asm.print_str("You don't see a towel here.\n")
    asm.jump("main_loop")
    asm.label("take_towel_room_ok")
    asm.je_var_consts(G_LIGHT, [0], "too_dark")
    asm.insert_obj(OBJ_TOWEL, OBJ_PLAYER)
    asm.add_var_const(G_SCORE, 10, G_SCORE)
    asm.print_str("Taken! You sling the towel over your shoulder like a seasoned frood. (+10 pts)\n")
    asm.jump("main_loop")

    asm.label("take_guide")
    asm.jin_const(OBJ_GUIDE, OBJ_PLAYER, "already_have")
    asm.je_var_consts(G_ROOM, [OBJ_BEDROOM], "take_guide_room_ok")
    asm.print_str("You don't see the Guide here.\n")
    asm.jump("main_loop")
    asm.label("take_guide_room_ok")
    asm.je_var_consts(G_LIGHT, [0], "too_dark")
    asm.insert_obj(OBJ_GUIDE, OBJ_PLAYER)
    asm.add_var_const(G_SCORE, 10, G_SCORE)
    asm.print_str("Taken! Its e-ink screen gleams softly in your palm. (+10 pts)\n")
    asm.jump("main_loop")

    asm.label("already_have")
    asm.print_str("You already have that.\n")
    asm.jump("main_loop")

    asm.label("too_dark")
    asm.print_str("It's pitch black! Turn on the light first ('light').\n")
    asm.jump("main_loop")

    # EXAMINE / READ
    asm.label("cmd_exam")
    asm.je_var_consts(G_W2, [word_addr["guide"]], "exam_guide")
    asm.je_var_consts(G_W2, [word_addr["towel"]], "exam_towel")
    asm.call_0("r_describe")
    asm.jump("main_loop")

    asm.label("exam_guide")
    asm.print_str("DON'T PANIC!\nEntry on Earth: 'Mostly harmless.'\nEntry on Hitching: 'Bring a towel, head east to the pub, and thumb a passing starship!'\n")
    asm.jump("main_loop")

    asm.label("exam_towel")
    asm.print_str("A slightly frayed, enormously reassuring cotton towel.\n")
    asm.jump("main_loop")

    # MOVEMENT
    asm.label("cmd_south")
    asm.je_var_consts(G_ROOM, [OBJ_BEDROOM], "go_lawn")
    asm.print_str("You can't go south from here.\n")
    asm.jump("main_loop")
    asm.label("go_lawn")
    asm.store_var_const(G_ROOM, OBJ_LAWN)
    asm.call_0("r_describe")
    asm.jump("main_loop")

    asm.label("cmd_north")
    asm.je_var_consts(G_ROOM, [OBJ_LAWN], "go_bed")
    asm.print_str("You can't go north from here.\n")
    asm.jump("main_loop")
    asm.label("go_bed")
    asm.store_var_const(G_ROOM, OBJ_BEDROOM)
    asm.call_0("r_describe")
    asm.jump("main_loop")

    asm.label("cmd_east")
    asm.je_var_consts(G_ROOM, [OBJ_LAWN], "go_pub")
    asm.print_str("You can't go east from here.\n")
    asm.jump("main_loop")
    asm.label("go_pub")
    asm.store_var_const(G_ROOM, OBJ_PUB)
    asm.call_0("r_describe")
    asm.jump("main_loop")

    asm.label("cmd_west")
    asm.je_var_consts(G_ROOM, [OBJ_PUB], "go_lawn")
    asm.print_str("You can't go west from here.\n")
    asm.jump("main_loop")

    # HITCH (win condition!)
    asm.label("cmd_hitch")
    asm.je_var_consts(G_ROOM, [OBJ_PUB], "hitch_at_pub")
    asm.print_str("You raise your thumb, but no starship is listening here. Try the pub to the east!\n")
    asm.jump("main_loop")
    asm.label("hitch_at_pub")
    asm.jin_const(OBJ_TOWEL, OBJ_PLAYER, "hitch_win")
    asm.print_str("Ford shakes his head: 'Never hitch a starship without your towel! Go back north and grab it.'\n")
    asm.jump("main_loop")

    asm.label("hitch_win")
    asm.store_var_const(G_ROOM, OBJ_SHIP)
    asm.add_var_const(G_SCORE, 10, G_SCORE)
    asm.print_str("BZAP! With an Improbability Factor of 2^276,709 to 1, you materialize aboard the Heart of Gold!\n")
    asm.print_str("Score: ")
    asm.print_num_var(G_SCORE)
    asm.print_str(" / 40 in ")
    asm.print_num_var(G_TURNS)
    asm.print_str(" turns. YOU WIN! (Drop hhgg.z3 into /games/ for the full Infocom epic.)\n")
    asm.quit()

    asm.label("cmd_wait")
    asm.print_str("A yellow bulldozer rumbles ominously in the distance.\n")
    asm.jump("main_loop")

    asm.label("cmd_help")
    asm.print_str("Commands: look, light, take towel, take guide, read guide, inventory, n/s/e/w, hitch, save, restore, quit.\n")
    asm.jump("main_loop")

    asm.label("cmd_save")
    asm.save_branch("save_ok")
    asm.print_str("Save failed.\n")
    asm.jump("main_loop")
    asm.label("save_ok")
    asm.print_str("Game saved to SD card.\n")
    asm.jump("main_loop")

    asm.label("cmd_restore")
    asm.restore_branch("restore_ok")
    asm.print_str("No saved game found yet.\n")
    asm.jump("main_loop")
    asm.label("restore_ok")
    asm.print_str("Game restored!\n")
    asm.jump("main_loop")

    asm.label("cmd_quit")
    asm.print_str("So long, and thanks for all the fish!\n")
    asm.quit()

    # Routine: r_describe (0 locals)
    asm.align_even()
    asm.label("r_describe")
    asm.emit(b"\x00")  # 0 locals
    asm.je_var_consts(G_ROOM, [OBJ_BEDROOM], "desc_bed")
    asm.je_var_consts(G_ROOM, [OBJ_LAWN], "desc_lawn")
    asm.je_var_consts(G_ROOM, [OBJ_PUB], "desc_pub")
    asm.print_str("Heart of Gold Bridge. Sleek white consoles hum around you.\n")
    asm.rtrue()

    asm.label("desc_bed")
    asm.je_var_consts(G_LIGHT, [1], "desc_bed_lit")
    asm.print_str("Dark Bedroom\nYou wake up in pitch darkness. Something outside is rattling the windows. A light switch is within reach ('light').\n")
    asm.rtrue()

    asm.label("desc_bed_lit")
    asm.print_str("Bedroom (Lit)\nMorning sun leaks past the curtains. The front door leads south ('s').\n")
    asm.jin_const(OBJ_TOWEL, OBJ_BEDROOM, "see_towel")
    asm.jump("chk_see_guide")
    asm.label("see_towel")
    asm.print_str("A folded striped towel rests on the chair ('take towel').\n")
    asm.label("chk_see_guide")
    asm.jin_const(OBJ_GUIDE, OBJ_BEDROOM, "see_guide")
    asm.rtrue()
    asm.label("see_guide")
    asm.print_str("A glowing e-ink Guide sits on the nightstand ('take guide').\n")
    asm.rtrue()

    asm.label("desc_lawn")
    asm.print_str("Front Lawn\nA bright yellow bulldozer idles inches from your hedge! Your house is north ('n'), and the village pub is east ('e').\n")
    asm.rtrue()

    asm.label("desc_pub")
    asm.print_str("The Horse & Groom Pub\nFord slides you a glass of water and taps a blinking electronic thumb. 'Big ships overhead - say hitch whenever you have your towel!' The lawn is west ('w').\n")
    asm.rtrue()

    code_bytes = asm.resolve(CODE_BASE)

    # Assemble full story image
    total_size = CODE_BASE + len(code_bytes)
    if total_size % 2:
        total_size += 1
    img = bytearray(total_size)

    # Header
    img[0x00] = 3  # Z-Machine Version 3
    img[0x01] = 0x00
    img[0x04:0x06] = CODE_BASE.to_bytes(2, "big")
    img[0x06:0x08] = CODE_BASE.to_bytes(2, "big")
    img[0x08:0x0A] = DICT_ADDR.to_bytes(2, "big")
    img[0x0A:0x0C] = OBJ_TABLE_ADDR.to_bytes(2, "big")
    img[0x0C:0x0E] = GLOBALS_ADDR.to_bytes(2, "big")
    img[0x0E:0x10] = STATIC_MEM.to_bytes(2, "big")
    img[0x1A:0x1C] = (total_size // 2).to_bytes(2, "big")

    # Text & Parse buffer max lengths
    img[TEXT_BUF] = 60
    img[PARSE_BUF] = 8

    # Object table (62 B defaults + 7 objects x 9 B + property tables with short names)
    num_objs = 7
    prop_cursor = OBJ_TABLE_ADDR + 62 + num_objs * 9
    for oid in range(1, num_objs + 1):
        entry = OBJ_TABLE_ADDR + 62 + (oid - 1) * 9
        parent, sib, child = obj_tree[oid]
        img[entry + 4] = parent
        img[entry + 5] = sib
        img[entry + 6] = child
        img[entry + 7 : entry + 9] = prop_cursor.to_bytes(2, "big")
        zname = encode_zstring(obj_names[oid])
        img[prop_cursor] = len(zname) // 2
        img[prop_cursor + 1 : prop_cursor + 1 + len(zname)] = zname
        img[prop_cursor + 1 + len(zname)] = 0  # end of properties
        prop_cursor += 2 + len(zname)
    assert prop_cursor <= STATIC_MEM, f"Object table overflowed static memory: {prop_cursor:#x}"

    # Dictionary & Code
    img[DICT_ADDR : DICT_ADDR + len(dict_bytes)] = dict_bytes
    img[CODE_BASE : CODE_BASE + len(code_bytes)] = code_bytes

    return bytes(img)


def main() -> None:
    story = build_dont_panic_z3()
    lines = [
        "#pragma once",
        "",
        "// Auto-generated by scripts/generate_dont_panic_z3.py",
        f"// Genuine Z-Machine v3 starter adventure ({len(story)} bytes) seeded to /games/Dont Panic.z3",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace zmachine {",
        "",
        f"inline constexpr size_t STARTER_Z3_SIZE = {len(story)};",
        f"inline constexpr uint8_t STARTER_Z3_STORY[{len(story)}] = {{",
    ]
    for i in range(0, len(story), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in story[i : i + 16])
        lines.append(f"    {chunk},")
    lines += ["};", "", "}  // namespace zmachine", ""]
    OUT_HEADER.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {OUT_HEADER} ({len(story)} bytes, Z-Machine v{story[0]})")


if __name__ == "__main__":
    main()
