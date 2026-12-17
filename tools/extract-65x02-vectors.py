#!/usr/bin/env python3
"""Extract the committed NMOS 6510 reference vectors.

The source is SingleStepTests/65x02 (MIT), pinned below. Its JSON is untrusted
input: each file must match its SHA-256 in 65x02-v1.sha256, and every case is
validated before any of it can reach the generated C. That manifest also pins
the committed header, which --self-test checks without the source files.
Run with python3 -I.
"""

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import sys
import tempfile
import urllib.request

COMMIT = "2f6980a2d95757486c7bee24355c360e40e2a224"
BASE_URL = (
    "https://raw.githubusercontent.com/SingleStepTests/65x02/"
    + COMMIT
    + "/6502/v1/"
)
PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
MANIFEST = os.path.join(PROJECT_ROOT, "tools", "65x02-v1.sha256")
HEADER = os.path.join(PROJECT_ROOT, "tests", "fixtures", "nmos_cpu_vectors.h")
REGENERATE = (
    "python3 -I tools/extract-65x02-vectors.py --source /path/to/65x02-cache "
    "--fetch --out tests/fixtures/nmos_cpu_vectors.h"
)
MAX_CYCLES = 8
# BRK ends with nine RAM bytes: six it reads and the three it pushes.
MAX_RAM = 9
CASE_NAME = re.compile(r"[0-9a-f]{2}( [0-9a-f]{2})*")

# Every documented NMOS opcode: mnemonic and addressing mode.
_DOCUMENTED = """
00 BRK imp    01 ORA indx   05 ORA zp     06 ASL zp     08 PHP imp
09 ORA imm    0A ASL acc    0D ORA abs    0E ASL abs    10 BPL rel
11 ORA indy   15 ORA zpx    16 ASL zpx    18 CLC imp    19 ORA absy
1D ORA absx   1E ASL absx   20 JSR abs    21 AND indx   24 BIT zp
25 AND zp     26 ROL zp     28 PLP imp    29 AND imm    2A ROL acc
2C BIT abs    2D AND abs    2E ROL abs    30 BMI rel    31 AND indy
35 AND zpx    36 ROL zpx    38 SEC imp    39 AND absy   3D AND absx
3E ROL absx   40 RTI imp    41 EOR indx   45 EOR zp     46 LSR zp
48 PHA imp    49 EOR imm    4A LSR acc    4C JMP abs    4D EOR abs
4E LSR abs    50 BVC rel    51 EOR indy   55 EOR zpx    56 LSR zpx
58 CLI imp    59 EOR absy   5D EOR absx   5E LSR absx   60 RTS imp
61 ADC indx   65 ADC zp     66 ROR zp     68 PLA imp    69 ADC imm
6A ROR acc    6C JMP ind    6D ADC abs    6E ROR abs    70 BVS rel
71 ADC indy   75 ADC zpx    76 ROR zpx    78 SEI imp    79 ADC absy
7D ADC absx   7E ROR absx   81 STA indx   84 STY zp     85 STA zp
86 STX zp     88 DEY imp    8A TXA imp    8C STY abs    8D STA abs
8E STX abs    90 BCC rel    91 STA indy   94 STY zpx    95 STA zpx
96 STX zpy    98 TYA imp    99 STA absy   9A TXS imp    9D STA absx
A0 LDY imm    A1 LDA indx   A2 LDX imm    A4 LDY zp     A5 LDA zp
A6 LDX zp     A8 TAY imp    A9 LDA imm    AA TAX imp    AC LDY abs
AD LDA abs    AE LDX abs    B0 BCS rel    B1 LDA indy   B4 LDY zpx
B5 LDA zpx    B6 LDX zpy    B8 CLV imp    B9 LDA absy   BA TSX imp
BC LDY absx   BD LDA absx   BE LDX absy   C0 CPY imm    C1 CMP indx
C4 CPY zp     C5 CMP zp     C6 DEC zp     C8 INY imp    C9 CMP imm
CA DEX imp    CC CPY abs    CD CMP abs    CE DEC abs    D0 BNE rel
D1 CMP indy   D5 CMP zpx    D6 DEC zpx    D8 CLD imp    D9 CMP absy
DD CMP absx   DE DEC absx   E0 CPX imm    E1 SBC indx   E4 CPX zp
E5 SBC zp     E6 INC zp     E8 INX imp    E9 SBC imm    EA NOP imp
EC CPX abs    ED SBC abs    EE INC abs    F0 BEQ rel    F1 SBC indy
F5 SBC zpx    F6 INC zpx    F8 SED imp    F9 SBC absy   FD SBC absx
FE INC absx
"""


def _documented():
    words = _DOCUMENTED.split()
    table = {}
    for index in range(0, len(words), 3):
        table[int(words[index], 16)] = (words[index + 1], words[index + 2])
    if len(table) != 151:
        raise SystemExit("opcode table does not hold 151 opcodes")
    return table


OPCODES = _documented()

class Refused(Exception):
    """The input or the request is not acceptable."""


def _integer(value, limit, what):
    if type(value) is not int or value < 0 or value > limit:
        raise Refused("%s is not an integer in 0..%d" % (what, limit))
    return value


def _entries(value, limit, what):
    if type(value) is not list or len(value) > limit:
        raise Refused("%s is not a list of at most %d entries" % (what, limit))
    return value


def _state(value, what):
    if type(value) is not dict:
        raise Refused("%s state is not an object" % what)
    state = {}
    for key in ("pc", "s", "a", "x", "y", "p"):
        limit = 0xFFFF if key == "pc" else 0xFF
        state[key] = _integer(
            value.get(key), limit, "%s register %s" % (what, key)
        )
    ram = []
    for entry in _entries(value.get("ram"), MAX_RAM, what + " ram"):
        if type(entry) is not list or len(entry) != 2:
            raise Refused("%s ram entry is not a pair" % what)
        ram.append(
            (
                _integer(entry[0], 0xFFFF, what + " ram address"),
                _integer(entry[1], 0xFF, what + " ram value"),
            )
        )
    state["ram"] = ram
    return state


def validate_case(case):
    if type(case) is not dict:
        raise Refused("case is not an object")
    name = case.get("name")
    if type(name) is not str or CASE_NAME.fullmatch(name) is None:
        raise Refused("case name is not hex byte pairs separated by spaces")
    cycles = []
    for entry in _entries(case.get("cycles"), MAX_CYCLES, "cycles"):
        if type(entry) is not list or len(entry) != 3:
            raise Refused("cycle is not a triple")
        if entry[2] not in ("read", "write"):
            raise Refused("access kind is not read or write")
        cycles.append(
            (
                _integer(entry[0], 0xFFFF, "cycle address"),
                _integer(entry[1], 0xFF, "cycle value"),
                1 if entry[2] == "write" else 0,
            )
        )
    if not cycles:
        raise Refused("case has no cycles")
    return {
        "name": name,
        "initial": _state(case.get("initial"), "initial"),
        "final": _state(case.get("final"), "final"),
        "cycles": cycles,
    }


def file_name(opcode):
    return "%02x.json" % opcode


def check_source_directory(directory):
    """Refuse a source directory at or below the checkout."""
    current = os.path.realpath(directory)
    while True:
        if os.path.exists(current) and os.path.samefile(current, PROJECT_ROOT):
            raise Refused("source directory is inside the checkout")
        parent = os.path.dirname(current)
        if parent == current:
            return
        current = parent


def _download(directory, opcode):
    target = os.path.join(directory, file_name(opcode))
    with urllib.request.urlopen(BASE_URL + file_name(opcode), timeout=120) as reply:
        data = reply.read()
    handle, partial = tempfile.mkstemp(dir=directory, suffix=".partial")
    try:
        with os.fdopen(handle, "wb") as out:
            out.write(data)
        os.replace(partial, target)
    finally:
        if os.path.exists(partial):
            os.remove(partial)


def fetch_missing(directory, opcodes):
    check_source_directory(directory)
    os.makedirs(directory, exist_ok=True)
    missing = [
        opcode
        for opcode in opcodes
        if not os.path.isfile(os.path.join(directory, file_name(opcode)))
    ]
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        list(pool.map(lambda opcode: _download(directory, opcode), missing))


def pinned_digests():
    """File name to SHA-256, in sha256sum format."""
    with open(MANIFEST, "r", encoding="ascii") as manifest:
        return {name: digest for digest, name in map(str.split, manifest)}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def load_cases(directory, opcode, digests):
    """The single entry path from a source directory to validated cases."""
    check_source_directory(directory)
    path = os.path.join(directory, file_name(opcode))
    try:
        with open(path, "rb") as source:
            data = source.read()
        if sha256(data) != digests.get(file_name(opcode)):
            raise Refused(
                "%s does not match the pinned digest; delete it and use --fetch"
                % file_name(opcode)
            )
        document = json.loads(data)
    except (OSError, ValueError, RecursionError) as error:
        raise Refused("cannot read %s: %s" % (file_name(opcode), error)) from error
    if type(document) is not list:
        raise Refused("%s is not a list of cases" % file_name(opcode))
    return [validate_case(case) for case in document]


def categories(opcode):
    """Required (label, predicate) pairs for one opcode."""
    mnemonic, mode = OPCODES[opcode]
    required = [("ordinary", lambda case: True)]

    def require(label, predicate):
        required.append((label, predicate))

    def operand(case):
        ram = dict(case["initial"]["ram"])
        return ram[(case["initial"]["pc"] + 1) & 0xFFFF]

    def crosses(case):
        start = case["initial"]
        ram = dict(start["ram"])
        if mode == "indy":
            return ram[operand(case)] + start["y"] > 0xFF
        return operand(case) + start["x" if mode == "absx" else "y"] > 0xFF

    def wraps(case):
        return operand(case) + case["initial"]["y" if mode == "zpy" else "x"] > 0xFF

    def initial(register, mask):
        return lambda case: case["initial"][register] & mask != 0

    def final(register, mask):
        return lambda case: case["final"][register] & mask != 0

    def negate(predicate):
        return lambda case: not predicate(case)

    def both(first, second):
        return lambda case: first(case) and second(case)

    if mode in ("absx", "absy", "indy"):
        require("page cross", crosses)
        require("no page cross", negate(crosses))
    if mode in ("zpx", "zpy"):
        require("index wraps past $FF", wraps)
        require("index does not wrap", negate(wraps))
    if mode == "indx":
        require("operand plus X wraps", wraps)
        require(
            "pointer at $FF",
            lambda case: (operand(case) + case["initial"]["x"]) & 0xFF == 0xFF,
        )
    if mode == "indy":
        require("pointer at $FF", lambda case: operand(case) == 0xFF)
    if mode == "ind":
        require("pointer low byte $FF", lambda case: operand(case) == 0xFF)
    if mode == "rel":
        require("not taken", lambda case: len(case["cycles"]) == 2)
        require("taken same page", lambda case: len(case["cycles"]) == 3)
        require(
            "forward page cross",
            lambda case: len(case["cycles"]) == 4 and operand(case) < 0x80,
        )
        require(
            "backward page cross",
            lambda case: len(case["cycles"]) == 4 and operand(case) >= 0x80,
        )

    if mnemonic in ("ADC", "SBC"):
        decimal = initial("p", 0x08)
        binary = negate(decimal)
        carry_in = initial("p", 0x01)
        carry_out = final("p", 0x01)
        if mnemonic == "SBC":
            carry_out = negate(carry_out)

        def non_bcd(case):
            values = (case["initial"]["a"], case["cycles"][-1][1])
            return any(v & 15 > 9 or v >> 4 > 9 for v in values)

        require(
            "binary carry out " + ("set" if mnemonic == "ADC" else "clear"),
            both(binary, carry_out),
        )
        require("binary overflow", both(binary, final("p", 0x40)))
        require("decimal carry in 0", both(decimal, negate(carry_in)))
        require("decimal carry in 1", both(decimal, carry_in))
        require("decimal non-BCD nibble", both(decimal, non_bcd))
        if mnemonic == "ADC":

            def high_sum_below_wrap(case):
                a = case["initial"]["a"]
                value = case["cycles"][-1][1]
                low = (a & 15) + (value & 15) + (case["initial"]["p"] & 1)
                if low >= 10:
                    low = ((low + 6) & 15) + 16
                return 160 <= (a & 240) + (value & 240) + low <= 175

            require("decimal high sum 160..175", both(decimal, high_sum_below_wrap))

    if mnemonic in ("PHA", "PHP", "PLA", "PLP", "JSR", "RTS", "RTI", "BRK"):
        require("SP 0 or 1", lambda case: case["initial"]["s"] <= 1)
        require("SP $FE or $FF", lambda case: case["initial"]["s"] >= 0xFE)

    if mnemonic in ("CMP", "CPX", "CPY", "INC", "DEC", "LDA", "LDX", "LDY"):
        require("Z set", final("p", 0x02))
        require("N set", final("p", 0x80))

    if mnemonic in ("ASL", "LSR", "ROL", "ROR"):
        if mnemonic in ("ASL", "LSR"):
            require("carry out set", final("p", 0x01))
            require("carry out clear", negate(final("p", 0x01)))
        else:
            require("carry in set", initial("p", 0x01))
            require("carry in clear", negate(initial("p", 0x01)))
            require("carry out set", final("p", 0x01))
        require("Z set", final("p", 0x02))
        if mnemonic != "LSR":
            require("N set", final("p", 0x80))
    return required


def select(opcode, cases):
    """First match in file order per category, duplicates merged."""
    chosen = {}
    for label, predicate in categories(opcode):
        for index, case in enumerate(cases):
            try:
                matched = predicate(case)
            except KeyError as error:
                raise Refused(
                    "%s case omits a RAM address it uses" % file_name(opcode)
                ) from error
            if matched:
                chosen.setdefault(index, []).append(label)
                break
        else:
            raise Refused("%s has no case for: %s" % (file_name(opcode), label))
    return [(cases[index], chosen[index]) for index in sorted(chosen)]


def _registers(state):
    return "{0x%04X, 0x%02X, 0x%02X, 0x%02X, 0x%02X, 0x%02X}" % (
        state["pc"],
        state["a"],
        state["x"],
        state["y"],
        state["p"],
        state["s"],
    )


def _ram(entries):
    return "{%s}" % ", ".join("{0x%04X, 0x%02X}" % entry for entry in entries)


def render(selected):
    lines = [
        "#ifndef ADMIRAL64_NMOS_CPU_VECTORS_H",
        "#define ADMIRAL64_NMOS_CPU_VECTORS_H",
        "",
        "/*",
        " * Generated file. Do not edit.",
        " *",
        " * Selected cases from SingleStepTests/65x02, commit",
        " * %s." % COMMIT,
        " * MIT License, Copyright (c) 2024 Thomas Harte et al",
        " * (NOTICE-65X02.md).",
        " *",
        " * Regenerate with:",
        " *   %s" % REGENERATE,
        " */",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct a64_cpu_vector_registers {",
        "  uint16_t pc;",
        "  uint8_t a, x, y, p, sp;",
        "} a64_cpu_vector_registers;",
        "",
        "typedef struct a64_cpu_vector_ram {",
        "  uint16_t address;",
        "  uint8_t value;",
        "} a64_cpu_vector_ram;",
        "",
        "typedef struct a64_cpu_vector_cycle {",
        "  uint16_t address;",
        "  uint8_t value;",
        "  uint8_t write;",
        "} a64_cpu_vector_cycle;",
        "",
        "typedef struct a64_cpu_vector {",
        "  const char *name;",
        "  uint8_t opcode;",
        "  a64_cpu_vector_registers initial, final;",
        "  uint8_t initial_ram_count, final_ram_count, cycle_count;",
        "  a64_cpu_vector_ram initial_ram[%d], final_ram[%d];"
        % (MAX_RAM, MAX_RAM),
        "  a64_cpu_vector_cycle cycles[%d];" % MAX_CYCLES,
        "} a64_cpu_vector;",
        "",
        "static const a64_cpu_vector a64_cpu_vectors[] = {",
    ]
    for opcode, case, labels in selected:
        start, end = case["initial"], case["final"]
        lines.append("    /* 6502/v1/%s: %s */" % (file_name(opcode), "; ".join(labels)))
        lines.append('    {"%s", 0x%02X,' % (case["name"], opcode))
        lines.append("     %s, %s," % (_registers(start), _registers(end)))
        lines.append(
            "     %d, %d, %d,"
            % (len(start["ram"]), len(end["ram"]), len(case["cycles"]))
        )
        lines.append("     %s," % _ram(start["ram"]))
        lines.append("     %s," % _ram(end["ram"]))
        lines.append(
            "     {%s}},"
            % ", ".join("{0x%04X, 0x%02X, %d}" % cycle for cycle in case["cycles"])
        )
    lines += ["};", "", "#endif", ""]
    return "\n".join(lines)


def extract(source, out, fetch):
    opcodes = sorted(OPCODES)
    if fetch:
        fetch_missing(source, opcodes)
    digests = pinned_digests()
    selected = []
    for opcode in opcodes:
        for case, labels in select(opcode, load_cases(source, opcode, digests)):
            selected.append((opcode, case, labels))
    text = render(selected)
    with open(out, "w", encoding="ascii", newline="\n") as target:
        target.write(text)
    print("extracted opcodes=%d vectors=%d" % (len(opcodes), len(selected)))


def self_test():
    def record():
        state = {"pc": 1, "s": 2, "a": 3, "x": 4, "y": 5, "p": 6, "ram": [[1, 234]]}
        return {
            "name": "ea 00 01",
            "initial": state,
            "final": dict(state),
            "cycles": [[1, 234, "read"], [2, 0, "read"]],
        }

    def bad_name(case):
        case["name"] = 'ea", 0); system("x'

    def bad_register(case):
        case["initial"]["a"] = 256

    def bad_access(case):
        case["cycles"][0][2] = "fetch"

    checks = (
        ("valid control", None, None),
        ("case name", bad_name, "case name is not hex byte pairs"),
        ("register range", bad_register, "initial register a is not an integer"),
        ("access kind", bad_access, "access kind is not read or write"),
    )
    failures = []
    with tempfile.TemporaryDirectory() as directory:
        for label, damage, expected in checks:
            case = record()
            if damage is not None:
                damage(case)
            data = json.dumps([case]).encode("ascii")
            with open(os.path.join(directory, file_name(0xEA)), "wb") as out:
                out.write(data)
            try:
                loaded = load_cases(directory, 0xEA, {file_name(0xEA): sha256(data)})
            except Refused as refusal:
                if expected is None or expected not in str(refusal):
                    failures.append("%s: unexpected refusal: %s" % (label, refusal))
            else:
                if expected is not None:
                    failures.append("%s: was accepted" % label)
                elif len(loaded) != 1:
                    failures.append("%s: did not load one case" % label)
        # A well-formed file that is not the pinned one, such as a stale cache.
        with open(
            os.path.join(directory, file_name(0xEA)), "w", encoding="ascii"
        ) as out:
            json.dump([record()], out)
        try:
            load_cases(directory, 0xEA, pinned_digests())
        except Refused as refusal:
            if "does not match the pinned digest" not in str(refusal):
                failures.append("unpinned source: unexpected refusal: %s" % refusal)
        else:
            failures.append("unpinned source: was accepted")
    try:
        load_cases(os.path.join(PROJECT_ROOT, "tests"), 0xEA, {})
    except Refused as refusal:
        if "source directory is inside the checkout" not in str(refusal):
            failures.append("source inside checkout: unexpected refusal: %s" % refusal)
    else:
        failures.append("source inside checkout: was accepted")
    digests = pinned_digests()
    if any(file_name(opcode) not in digests for opcode in OPCODES):
        failures.append("manifest: does not pin every documented opcode")
    with open(HEADER, "rb") as header:
        if sha256(header.read()) != digests.get(os.path.basename(HEADER)):
            failures.append("committed header: does not match the pinned digest")
    for failure in failures:
        print("extractor self-test: FAILED %s" % failure, file=sys.stderr)
    if failures:
        return 1
    print("extractor self-test: passed")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--source", metavar="DIR", help="directory of 6502/v1 JSON")
    parser.add_argument("--fetch", action="store_true", help="download missing files")
    parser.add_argument("--out", metavar="FILE", help="header to write")
    parser.add_argument("--self-test", action="store_true", help="check refusals")
    options = parser.parse_args()
    if options.self_test:
        return self_test()
    if options.source is None or options.out is None:
        parser.error("--source and --out are required")
    try:
        extract(options.source, options.out, options.fetch)
    except (Refused, OSError) as error:
        print("extract-65x02-vectors: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
