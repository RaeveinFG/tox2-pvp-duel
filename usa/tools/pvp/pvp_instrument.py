"""Prepare the generated PPU code for the PvP trainer.

Run from the tox2-recomp repository root, after the normal build has generated generated/ppu from
your own copy of the game, and before building again. The script edits only files on your machine.
This repository ships no generated code.

What it does:
1. Appends tox2PvpSide to generated/ppu/ppu_funcs.h.
2. Routes every read of an actor's side marker (+0x34) in generated/ppu/ppu_chunk_*.c through
   tox2PvpSide with a site number, and writes pvp-sites.tsv (site number -> function).
3. Makes the same-team test in fn_00065ffc (sites 271/272) caller-aware via tox2PvpSideFrom, so
   pvp-pad-sites.txt can list it as "site@caller".
4. 1v1 AC rules: guarding gives no AC while tox2_pvp_guard_ac_off is set (both add-AC calls in
   fn_0005d2dc), and critical hits keep adding bonus AC past the game's 3 while
   tox2_pvp_crit_ac_uncapped is set (the per-type limit in fn_00249bb8, type 1 = critical hit).

The site numbers in pvp-pad-sites.txt depend on the generated code being exactly what ps3tool emits
for BLJS10188 at the tox2-recomp commit named in the README. The script checks that site 271 lands
in fn_00065ffc and stops otherwise.
"""

import glob
import json
import os
import re
import sys

GENERATED = "generated/ppu"
# The game's pad-reading functions, used only to mark sites in pvp-sites.tsv.
PAD_FUNCTIONS = {0x4f2fd0, 0x4f3010, 0x1f77a4, 0x1f7a40, 0x1f8a5c, 0x1f8968, 0x1f7888, 0x1f76e0, 0x1f78f8,
                 0x1f7958, 0x1f8ba0, 0x1f8bac}
READ = re.compile(r"tox2Read32\(base, \(uint32_t\)\(ctx->gpr\[(\d+)\] \+ 0x0000000000000034ull\)\)")
# A function with an entry in config/ppu_overrides.json is emitted as fn_ADDRESS_generated.
FUNC = re.compile(r"TOX2_PPU_FUNC\(fn_([0-9a-f]+)(?:_generated)?\) \{")
DEFINITION = re.compile(r"^TOX2_PPU_FUNC\(\w+\) \{", re.MULTILINE)
CALL = re.compile(r"TOX2_CALL\(fn_([0-9a-f]+)")
SAME_TEAM_FUNCTION = 0x00065bc4
SAME_TEAM_SITES = (271, 272)
# 1v1 AC rules: each line must occur exactly once in the generated code.
AC_EDITS = [
    ("    TOX2_CALL(fn_0005dd8c, 0x0005e06cu);\n",
     "    if (!tox2_pvp_guard_ac_off) { TOX2_CALL(fn_0005dd8c, 0x0005e06cu); }\n"),
    ("    TOX2_CALL(fn_0005dd8c, 0x0005e0d4u);\n",
     "    if (!tox2_pvp_guard_ac_off) { TOX2_CALL(fn_0005dd8c, 0x0005e0d4u); }\n"),
    ("L_00252348:\n    tox2CmpS(ctx, 0, (int32_t)ctx->gpr[7], 2);\n",
     "L_00252348:\n    tox2CmpS(ctx, 0, (int32_t)ctx->gpr[7], "
     "(tox2_pvp_crit_ac_uncapped && (int32_t)ctx->gpr[30] == 1) ? 0x7fffffff : 2);\n"),
]

HEADER_HELPER = """
// PvP trainer (added by tools/pvp_instrument.py): every read of an actor's side marker +0x34 goes
// through tox2PvpSide with a site number. While PvP puts party members on the enemy side the
// runtime lists their actors in tox2_pvp_pad_actors; a site reading such a marker is reported once through
// tox2_pvp_site_cb, and a site whose entry in tox2_pvp_site_override is set reads 0 (party) for
// them. The runtime (threads.cpp) defines the same selectany objects, so programs linking either
// side alone still link.
#define TOX2_PVP_SITES 4096u
__declspec(selectany) volatile uint32_t tox2_pvp_pad_actors[4] = {0};
__declspec(selectany) volatile uint8_t tox2_pvp_site_override[TOX2_PVP_SITES] = {0};
__declspec(selectany) volatile uint8_t tox2_pvp_site_seen[TOX2_PVP_SITES] = {0};
__declspec(selectany) void (*volatile tox2_pvp_site_cb)(uint32_t site, uint32_t fn) = 0;
// 1v1 AC rules, set by the runtime while the AC limit is on.
__declspec(selectany) volatile uint32_t tox2_pvp_guard_ac_off = 0;
__declspec(selectany) volatile uint32_t tox2_pvp_crit_ac_uncapped = 0;
static inline uint64_t tox2PvpSide(uint8_t* base, uint64_t reg, uint32_t site, uint32_t fn) {
    const uint32_t actor = (uint32_t)reg;
    const uint32_t value = tox2Read32(base, actor + 0x34u);
    if (actor == 0u || (actor != tox2_pvp_pad_actors[0] && actor != tox2_pvp_pad_actors[1] &&
                        actor != tox2_pvp_pad_actors[2] && actor != tox2_pvp_pad_actors[3])) {
        return value;
    }
    if (!tox2_pvp_site_seen[site]) {
        tox2_pvp_site_seen[site] = 1;
        void (*cb)(uint32_t, uint32_t) = tox2_pvp_site_cb;
        if (cb) cb(site, fn);
    }
    return tox2_pvp_site_override[site] ? 0u : value;
}
"""

CALLER_HELPER = """
// PvP trainer (added by tools/pvp_instrument.py): the same-team test in fn_00065bc4 serves both
// the arte code and the camera/lock-on code, so its overrides are chosen per caller (the return
// address the function was entered with). Pairs listed as "site@caller" in pvp-pad-sites.txt read
// 0 (party) for Jude, and each new pair is reported once.
__declspec(selectany) volatile uint32_t tox2_pvp_pair_site[64] = {0};
__declspec(selectany) volatile uint32_t tox2_pvp_pair_caller[64] = {0};
__declspec(selectany) volatile uint32_t tox2_pvp_pair_count = 0;
__declspec(selectany) void (*volatile tox2_pvp_pair_cb)(uint32_t site, uint32_t caller) = 0;
static uint32_t tox2_pvp_pair_seen_site[256];
static uint32_t tox2_pvp_pair_seen_caller[256];
static uint32_t tox2_pvp_pair_seen_count = 0;
static uint64_t tox2PvpSideFrom(uint8_t* base, uint64_t reg, uint32_t site, uint32_t caller) {
    const uint32_t actor = (uint32_t)reg;
    const uint32_t value = tox2Read32(base, actor + 0x34u);
    if (actor == 0u || (actor != tox2_pvp_pad_actors[0] && actor != tox2_pvp_pad_actors[1] &&
                        actor != tox2_pvp_pad_actors[2] && actor != tox2_pvp_pad_actors[3])) {
        return value;
    }
    uint32_t i;
    for (i = 0; i < tox2_pvp_pair_seen_count; i++) {
        if (tox2_pvp_pair_seen_site[i] == site && tox2_pvp_pair_seen_caller[i] == caller) break;
    }
    if (i == tox2_pvp_pair_seen_count && i < 256u) {
        tox2_pvp_pair_seen_site[i] = site;
        tox2_pvp_pair_seen_caller[i] = caller;
        tox2_pvp_pair_seen_count = i + 1u;
        void (*cb)(uint32_t, uint32_t) = tox2_pvp_pair_cb;
        if (cb) cb(site, caller);
    }
    const uint32_t count = tox2_pvp_pair_count;
    for (i = 0; i < count && i < 64u; i++) {
        if (tox2_pvp_pair_site[i] == site && tox2_pvp_pair_caller[i] == caller) return 0u;
    }
    return value;
}
"""


# The numbers in pvp-pad-sites.txt are those of the Japanese program; this list names them in the order the
# reads come in the American one.
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "pvp-site-numbers.json"), encoding="utf-8") as f:
    SITE_NUMBERS = json.load(f)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    header = GENERATED + "/ppu_funcs.h"
    if not os.path.exists(header):
        sys.exit("generated/ppu/ppu_funcs.h not found: run from the repository root after a normal build")
    if "tox2PvpSide" in read(header):
        # --if-needed (the launcher): an earlier run finished; its site map shows it got to the end.
        if "--if-needed" in sys.argv[1:] and os.path.exists("pvp-sites.tsv"):
            print("generated code is already instrumented")
            return
        sys.exit("generated code is already instrumented; regenerate it before running again")

    site = 0
    rows = []
    outputs = {}
    ac_found = {}
    for path in sorted(glob.glob(GENERATED + "/ppu_chunk_*.c")):
        text = read(path)
        starts = list(FUNC.finditer(text))
        # A function that is not found keeps its reads, and the numbers of all later sites shift. The numbers in
        # pvp-pad-sites.txt would then name other sites.
        if len(starts) != len(DEFINITION.findall(text)):
            sys.exit(f"{path}: a function has an unexpected name (different generated code); nothing written")
        if not starts:
            continue
        bounds = [(m.start(), starts[i + 1].start() if i + 1 < len(starts) else len(text), int(m.group(1), 16))
                  for i, m in enumerate(starts)]
        pieces = [text[:bounds[0][0]]]
        for start, end, address in bounds:
            body = text[start:end]
            calls_pad = bool({int(c, 16) for c in CALL.findall(body)} & PAD_FUNCTIONS)

            def replace(match, address=address, calls_pad=calls_pad):
                nonlocal site
                number = SITE_NUMBERS[site]
                site += 1
                rows.append((number, address, os.path.basename(path), int(calls_pad)))
                if address == SAME_TEAM_FUNCTION and number in SAME_TEAM_SITES:
                    return f"tox2PvpSideFrom(base, ctx->gpr[{match.group(1)}], {number}u, pvp_caller)"
                return f"tox2PvpSide(base, ctx->gpr[{match.group(1)}], {number}u, 0x{address:08x}u)"

            body = READ.sub(replace, body)
            if address == SAME_TEAM_FUNCTION:
                entry = re.search(r"TOX2_ENTER\(0x00065bc4u\);\n", body)
                if entry is None:
                    sys.exit("fn_00065bc4 has no TOX2_ENTER: unexpected generated code")
                body = body[:entry.end()] + "    const uint32_t pvp_caller = (uint32_t)ctx->lr;\n" + body[entry.end():]
            pieces.append(body)
        result = "".join(pieces)
        if len(FUNC.findall(result)) != len(starts):
            sys.exit(f"{path}: function count changed, nothing written")
        if "tox2PvpSideFrom" in result:
            includes = [m.end() for m in re.finditer(r"#include[^\n]*\n", result)]
            result = result[:includes[-1]] + CALLER_HELPER + result[includes[-1]:]
        for old, new in AC_EDITS:
            if old in result:
                ac_found[old] = ac_found.get(old, 0) + result.count(old)
                result = result.replace(old, new)
        if result != text:
            outputs[path] = result

    by_site = {number: address for number, address, _, _ in rows}
    if any(by_site.get(number) != SAME_TEAM_FUNCTION for number in SAME_TEAM_SITES):
        sys.exit("site numbers do not match this trainer's pvp-pad-sites.txt (different generated code); "
                 "nothing written")

    if any(ac_found.get(old) != 1 for old, _ in AC_EDITS):
        sys.exit("the AC rule lines are missing or repeated (different generated code); nothing written")

    for path, text in outputs.items():
        write(path, text)
    write(header, read(header) + HEADER_HELPER)
    with open("pvp-sites.tsv", "w", encoding="utf-8", newline="\n") as f:
        f.write("site\tfn\tchunk\tcalls_pad\n")
        for number, address, chunk, calls_pad in rows:
            f.write(f"{number}\t0x{address:08x}\t{chunk}\t{calls_pad}\n")
    print(f"{site} side-marker reads instrumented in {len(outputs)} files; site map in pvp-sites.tsv")


if __name__ == "__main__":
    main()
