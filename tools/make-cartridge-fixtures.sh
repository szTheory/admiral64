#!/bin/sh
set -eu
LC_ALL=C
export LC_ALL

# Writes nine authored, rights-cleared CRT fixtures into OUTPUT_DIR. The bytes
# match the in-memory builders in tests/cartridge_sweep.c, so every run is
# reproducible and carries no owner media.

usage() {
  printf '%s\n' 'Usage: tools/make-cartridge-fixtures.sh OUTPUT_DIR' >&2
  exit 2
}

fail() {
  printf 'make-cartridge-fixtures: %s\n' "$*" >&2
  exit 1
}

# pad_to FILE TARGET_BYTES: extend FILE with zero bytes to TARGET_BYTES.
pad_to() {
  current=$(wc -c < "$1" | tr -d ' ')
  [ "$current" -le "$2" ] || fail 'fixture grew past its expected size'
  [ "$current" -eq "$2" ] ||
    dd if=/dev/zero bs=1 count=$(( $2 - current )) >> "$1" 2>/dev/null
}

# octal_escape VALUE: print the POSIX octal escape for one byte (0..255).
octal_escape() {
  printf '\\%03o' "$1"
}

# write_byte FILE VALUE: append one byte, VALUE 0..255.
write_byte() {
  printf '%b' "$(octal_escape "$2")" >> "$1"
}

# write_packet_header FILE BANK: append one 16-byte 8 KiB CHIP packet header
# declaring BANK at $8000.
write_packet_header() {
  header_out=$1
  header_bank=$2
  printf 'CHIP\000\000\040\020\000\000' >> "$header_out"
  write_byte "$header_out" "$(( header_bank / 256 ))"
  write_byte "$header_out" "$(( header_bank % 256 ))"
  printf '\200\000\040\000' >> "$header_out"
}

# write_packet_header_4k FILE BANK: append one 16-byte 4 KiB CHIP packet header
# declaring BANK at $8000 (declared 4112, ROM type 0, image 4096).
write_packet_header_4k() {
  header_out=$1
  header_bank=$2
  printf 'CHIP\000\000\020\020\000\000' >> "$header_out"
  write_byte "$header_out" "$(( header_bank / 256 ))"
  write_byte "$header_out" "$(( header_bank % 256 ))"
  printf '\200\000\020\000' >> "$header_out"
}

# write_packet_header_8k_at FILE BANK LOAD: append one 16-byte 8 KiB CHIP packet
# header declaring BANK at LOAD (declared 8208, ROM type 0, image 8192).
write_packet_header_8k_at() {
  header_out=$1
  header_bank=$2
  header_load=$3
  printf 'CHIP\000\000\040\020\000\000' >> "$header_out"
  write_byte "$header_out" "$(( header_bank / 256 ))"
  write_byte "$header_out" "$(( header_bank % 256 ))"
  write_byte "$header_out" "$(( header_load / 256 ))"
  write_byte "$header_out" "$(( header_load % 256 ))"
  printf '\040\000' >> "$header_out"
}

# glyph_value BANK: the authored glyph-backed screen code for a bank, chosen
# from the text firmware's defined glyphs {$31, $36, $0B, $0F} as bank % 4.
glyph_value() {
  glyph_bank=$1
  case $(( glyph_bank % 4 )) in
    0) printf '49' ;;  # $31
    1) printf '54' ;;  # $36
    2) printf '11' ;;  # $0B
    *) printf '15' ;;  # $0F
  esac
}

[ "$#" -eq 1 ] || usage
directory=$1
[ -d "$directory" ] || fail 'output directory does not exist'

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-fixtures.XXXXXX")
cleanup() { rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

# A 64-byte header (name, length 0x40, version 0x0100, type 0, EXROM/GAME,
# reserved zeros, fixed "ADMIRAL64" name), one 8208-byte CHIP packet, and a
# ROML payload with cold/warm vectors to $8009 and CBM80 at $8004.
build_8k() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\000\000\001\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf 'CHIP\000\000\040\020\000\000\000\000\200\000\040\000' >> "$out"
  # Vectors, screen on, blue background, then INC $D020; JMP $8013 forever.
  printf '\011\200\011\200\303\302\315\070\060\251\033\215\021\320\251\006\215\041\320\356\040\320\114\023\200' >> "$out"
  pad_to "$out" 8272
}

# The KERNAL text boot shared by both 16 KiB encodings, written at $8000.
# It sets $01=$37 and $0288=$04 before CINT, runs IOINIT/CINT, copies the
# 32-byte $FD30 vector table to $0314, requires $A000 == $02 (the image's own
# ROMH[0]), prints the PETSCII line at $8100 through $FFD2, then sets the
# display and SID registers and spins.
write_16k_roml() {
  out=$1
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\170\251\067\205\001\251\004\215\210\002\040\204\377\040\201\377' >> "$out"
  printf '\242\037\275\060\375\235\024\003\312\020\367' >> "$out"
  printf '\255\000\240\311\002\320\105' >> "$out"
  printf '\242\000\275\000\201\360\007\040\322\377\350\114\055\200' >> "$out"
  printf '\251\033\215\021\320\251\024\215\030\320\251\006\215\041\320' >> "$out"
  printf '\251\000\215\040\320\251\017\215\030\324\251\040\215\001\324' >> "$out"
  printf '\251\000\215\005\324\251\360\215\006\324\251\021\215\004\324' >> "$out"
  printf '\114\146\200' >> "$out"
  # $8069-$806F zero fill, then the failure path at $8070.
  printf '\000\000\000\000\000\000\000' >> "$out"
  printf '\242\000\275\010\201\360\007\040\322\377\350\114\162\200' >> "$out"
  printf '\251\002\215\040\320\114\203\200' >> "$out"
  # Zero fill through $80FF, then the success and failure PETSCII messages.
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf '\061\066\113\040\117\113\000' >> "$out"
  printf '\000' >> "$out"
  printf '\061\066\113\040\116\117\000' >> "$out"
  pad_to "$out" 8272
}

# The same 8 KiB layout with GAME low, then a second CHIP at $A000 and an
# 8 KiB ROMH payload whose first byte is $02.
build_16k() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\000\000\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf 'CHIP\000\000\040\020\000\000\000\000\200\000\040\000' >> "$out"
  write_16k_roml "$out"
  printf 'CHIP\000\000\040\020\000\000\000\000\240\000\040\000' >> "$out"
  printf '\002' >> "$out"
  pad_to "$out" 16480
}

# The plain 16 KiB layout in the single-CHIP encoding the retail corpus uses:
# the same 64-byte header and ROML payload, but one CHIP packet at $8000 that
# declares 16400 bytes (16 header bytes plus both 8192-byte halves).
build_16k_single() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\000\000\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf 'CHIP\000\000\100\020\000\000\000\000\200\000\100\000' >> "$out"
  write_16k_roml "$out"
  printf '\002' >> "$out"
  pad_to "$out" 16464
}

# Ultimax: EXROM high / GAME low, a ROML CHIP at $8000 and a ROMH CHIP at
# $E000. The ROMH program is self-contained: it sets the port, VIC and SID
# registers, clears the screen, writes the "16K OK" screen codes, fills color
# RAM and spins. Its first byte is SEI ($78) and $FFFC points back at it.
build_ultimax() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\000\001\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf 'CHIP\000\000\040\020\000\000\000\000\200\000\040\000' >> "$out"
  printf '\011A64ULTIMAX' >> "$out"
  pad_to "$out" 8272
  printf 'CHIP\000\000\040\020\000\000\000\000\340\000\040\000' >> "$out"
  # SEI, then port and VIC registers ($00=$2F, $01=$37, D011=$1B, D016=$08,
  # D018=$14, D020=$02, D021=$00).
  printf '\170\251\057\205\000\251\067\205\001\251\033\215\021\320' >> "$out"
  printf '\251\010\215\026\320\251\024\215\030\320\251\002\215\040\320' >> "$out"
  printf '\251\000\215\041\320' >> "$out"
  # Clear $0400-$06FF to $20.
  printf '\251\040\242\000\235\000\004\235\000\005\235\000\006\350\320\364' >> "$out"
  # Clear $0700-$07E7 to $20.
  printf '\242\000\235\000\007\350\340\350\320\370' >> "$out"
  # Screen codes $31,$36,$0B,$20,$0F,$0B at $0400-$0405.
  printf '\251\061\215\000\004\251\066\215\001\004\251\013\215\002\004' >> "$out"
  printf '\251\040\215\003\004\251\017\215\004\004\251\013\215\005\004' >> "$out"
  # Color RAM $D800-$DBE7 to $01.
  printf '\251\001\242\000\235\000\330\235\000\331\235\000\332\350\320\364' >> "$out"
  printf '\242\000\235\000\333\350\340\350\320\370' >> "$out"
  # SID volume and a gated voice 1, then JMP $E092 (self).
  printf '\251\000\215\000\324\251\040\215\001\324\251\000\215\005\324' >> "$out"
  printf '\251\360\215\006\324\251\021\215\004\324\251\017\215\030\324' >> "$out"
  printf '\114\222\340' >> "$out"
  pad_to "$out" 16476
  printf '\000\340' >> "$out"
  pad_to "$out" 16480
}

# Magic Desk: hardware type 19, EXROM/GAME low, and three 8 KiB CHIP packets at
# $8000 declaring banks 1, 0 and 2 in that order. Bank 0 carries CBM80, a cold
# vector to $8009 and a copy loop that runs a routine from RAM at $C000; the
# routine selects banks through $DE00 and copies each bank's $8200 screen code
# into $0400-$0402. Each bank's $8200 byte is distinct.
build_magic_desk() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\023\000\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  # Declared bank 1, painted screen code $20 at $8200.
  printf 'CHIP\000\000\040\020\000\000\000\001\200\000\040\000' >> "$out"
  pad_to "$out" 592
  printf '\040' >> "$out"
  pad_to "$out" 8272
  # Declared bank 0: cold/warm vectors, CBM80 and the copy loop at $8009.
  printf 'CHIP\000\000\040\020\000\000\000\000\200\000\040\000' >> "$out"
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\242\000\275\000\201\235\000\300\350\320\367\114\000\300' >> "$out"
  pad_to "$out" 8544
  # The RAM routine at $8100 (copied to $C000): screen and SID setup, clear,
  # $DE00=0 -> $8200 to $0400, $DE00=1 -> $0401, $DE00=2 -> $0402,
  # $DE00=0 again, a gated voice, then spin at $C09C.
  printf '\170\251\057\205\000\251\067\205\001\251\033\215\021\320' >> "$out"
  printf '\251\010\215\026\320\251\024\215\030\320\251\002\215\040\320' >> "$out"
  printf '\251\000\215\041\320' >> "$out"
  printf '\251\040\242\000\235\000\004\235\000\005\235\000\006\350\320\364' >> "$out"
  printf '\242\000\235\000\007\350\340\350\320\370' >> "$out"
  printf '\251\001\242\000\235\000\330\235\000\331\235\000\332\350\320\364' >> "$out"
  printf '\242\000\235\000\333\350\340\350\320\370' >> "$out"
  printf '\251\000\215\000\336\255\000\202\215\000\004' >> "$out"
  printf '\251\001\215\000\336\255\000\202\215\001\004' >> "$out"
  printf '\251\002\215\000\336\255\000\202\215\002\004' >> "$out"
  printf '\251\000\215\000\336' >> "$out"
  printf '\251\000\215\000\324\251\040\215\001\324\251\000\215\005\324' >> "$out"
  printf '\251\360\215\006\324\251\021\215\004\324\251\017\215\030\324' >> "$out"
  printf '\114\232\300' >> "$out"
  pad_to "$out" 8800
  printf '\061' >> "$out"
  pad_to "$out" 16480
  # Declared bank 2, painted screen code $36 at $8200.
  printf 'CHIP\000\000\040\020\000\000\000\002\200\000\040\000' >> "$out"
  pad_to "$out" 17008
  printf '\066' >> "$out"
  pad_to "$out" 24688
}

# The RAM routine shared by the Ocean and GS3 fixtures. It runs from $C000
# after the bank-0 copy loop moves it there, sets the port and VIC registers,
# clears the screen and color RAM, then selects banks and paints their $8201
# glyph codes into $0400-$0403 before starting a gated SID voice.
write_fixture_setup() {
  printf '\170\251\057\205\000\251\067\205\001\251\033\215\021\320' >> "$1"
  printf '\251\010\215\026\320\251\024\215\030\320\251\002\215\040\320' >> "$1"
  printf '\251\000\215\041\320' >> "$1"
  printf '\251\040\242\000\235\000\004\235\000\005\235\000\006\350\320\364' >> "$1"
  printf '\242\000\235\000\007\350\340\350\320\370' >> "$1"
  printf '\251\001\242\000\235\000\330\235\000\331\235\000\332\350\320\364' >> "$1"
  printf '\242\000\235\000\333\350\340\350\320\370' >> "$1"
}

write_fixture_sid() {
  printf '\251\000\215\000\324\251\040\215\001\324\251\000\215\005\324' >> "$1"
  printf '\251\360\215\006\324\251\021\215\004\324\251\017\215\030\324' >> "$1"
}

# Ocean type 1: hardware type 5, EXROM/GAME 0/1, and four 8 KiB CHIP packets at
# $8000 declaring banks 0..3. Every bank carries the raw marker 0x40 + bank at
# $8200 and a glyph-backed screen code at $8201. Bank 0 carries CBM80, the
# cold/warm vectors and the copy loop at $8009; the routine selects each bank
# through a write to $DE00 and paints that bank's $8201 glyph at $0400-$0403.
# The raw marker stays at $8200 for the native assertion and is never copied
# into the screen matrix.
build_ocean() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\005\000\001\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  write_packet_header "$out" 0
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\242\000\275\000\201\235\000\300\350\320\367\114\000\300' >> "$out"
  pad_to "$out" 336
  write_fixture_setup "$out"
  printf '\251\000\215\000\336\255\001\202\215\000\004' >> "$out"
  printf '\251\001\215\000\336\255\001\202\215\001\004' >> "$out"
  printf '\251\002\215\000\336\255\001\202\215\002\004' >> "$out"
  printf '\251\003\215\000\336\255\001\202\215\003\004' >> "$out"
  printf '\251\000\215\000\336' >> "$out"
  write_fixture_sid "$out"
  printf '\114\245\300' >> "$out"
  pad_to "$out" 592
  write_byte "$out" 64
  write_byte "$out" 49
  pad_to "$out" 8272
  bank=1
  while [ "$bank" -le 3 ]; do
    write_packet_header "$out" "$bank"
    pad_to "$out" "$(( 592 + bank * 8208 ))"
    write_byte "$out" "$(( 64 + bank ))"
    write_byte "$out" "$(glyph_value "$bank")"
    pad_to "$out" "$(( 8272 + bank * 8208 ))"
    bank=$(( bank + 1 ))
  done
}

# GS3: hardware type 15, EXROM/GAME 0/1, and exactly 64 8 KiB CHIP packets at
# $8000 declaring banks 0..63. Every bank carries 0x40 + bank at $8200 and
# glyphs[bank % 4] at $8201. The routine selects banks by write address
# ($DE00, $DE05, $DE3F), paints each bank's $8201 glyph, then reads $DE00 to
# reset to bank 0 and paints bank 0's glyph at $0403.
build_gs3() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\017\000\001\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  write_packet_header "$out" 0
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\242\000\275\000\201\235\000\300\350\320\367\114\000\300' >> "$out"
  pad_to "$out" 336
  write_fixture_setup "$out"
  printf '\251\000\215\000\336\255\001\202\215\000\004' >> "$out"
  printf '\251\005\215\005\336\255\001\202\215\001\004' >> "$out"
  printf '\251\077\215\077\336\255\001\202\215\002\004' >> "$out"
  printf '\255\000\336\255\001\202\215\003\004' >> "$out"
  write_fixture_sid "$out"
  printf '\114\236\300' >> "$out"
  pad_to "$out" 592
  write_byte "$out" 64
  write_byte "$out" 49
  pad_to "$out" 8272
  bank=1
  while [ "$bank" -le 63 ]; do
    write_packet_header "$out" "$bank"
    pad_to "$out" "$(( 592 + bank * 8208 ))"
    write_byte "$out" "$(( 64 + bank ))"
    write_byte "$out" "$(glyph_value "$bank")"
    pad_to "$out" "$(( 8272 + bank * 8208 ))"
    bank=$(( bank + 1 ))
  done
}

# Dinamic: hardware type 17, EXROM/GAME 0/1, and exactly 16 8 KiB CHIP packets
# at $8000 declaring banks 0..15. Every bank carries 0x40 + bank at $8200 and
# glyphs[bank % 4] at $8201. Bank 0 carries CBM80, the cold/warm vectors and
# the copy loop at $8009; the routine runs from RAM at $C000 because a read of
# $DE00-$DE0F changes the ROML bank at the fetch address. The routine selects
# bank 0, 1 and 15 by a read of $DE00, $DE01 and $DE0F, paints each bank's
# $8201 glyph at $0400-$0402, reselects bank 0 by a read of $DE00 and paints
# its glyph at $0403, then starts a gated SID voice.
build_dinamic() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\021\000\001\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  write_packet_header "$out" 0
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\242\000\275\000\201\235\000\300\350\320\367\114\000\300' >> "$out"
  pad_to "$out" 336
  write_fixture_setup "$out"
  printf '\255\000\336\255\001\202\215\000\004' >> "$out"
  printf '\255\001\336\255\001\202\215\001\004' >> "$out"
  printf '\255\017\336\255\001\202\215\002\004' >> "$out"
  printf '\255\000\336\255\001\202\215\003\004' >> "$out"
  write_fixture_sid "$out"
  printf '\114\230\300' >> "$out"
  pad_to "$out" 592
  write_byte "$out" 64
  write_byte "$out" 49
  pad_to "$out" 8272
  bank=1
  while [ "$bank" -le 15 ]; do
    write_packet_header "$out" "$bank"
    pad_to "$out" "$(( 592 + bank * 8208 ))"
    write_byte "$out" "$(( 64 + bank ))"
    write_byte "$out" "$(glyph_value "$bank")"
    pad_to "$out" "$(( 8272 + bank * 8208 ))"
    bank=$(( bank + 1 ))
  done
}

# Zaxxon: hardware type 18, EXROM/GAME 0/0, one 4 KiB CHIP at $8000 (bank 0)
# and two 8 KiB CHIPs at $A000 (banks 0 and 1). The 4 KiB ROML is mirrored at
# $8000-$9FFF and carries CBM80, the cold/warm vectors and the copy loop at
# $8009; the routine runs from RAM at $C000 because every fetch from
# $8000-$8FFF selects ROMH bank 0. ROMH bank 0 carries 0x40 at $A200 and glyphs[0]
# at $A201; bank 1 carries 0x41 and glyphs[1]. The routine reads $8000 and
# $9000 to select ROMH banks 0 and 1 by address bit 12 and paints the selected
# bank's $A201 glyph at $0400-$0403, then starts a gated SID voice.
build_zaxxon() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\022\000\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  write_packet_header_4k "$out" 0
  printf '\011\200\011\200\303\302\315\070\060' >> "$out"
  printf '\242\000\275\000\201\235\000\300\350\320\367\114\000\300' >> "$out"
  pad_to "$out" 336
  write_fixture_setup "$out"
  printf '\255\000\200\255\001\242\215\000\004' >> "$out"
  printf '\255\000\220\255\001\242\215\001\004' >> "$out"
  printf '\255\000\200\255\001\242\215\002\004' >> "$out"
  printf '\255\000\220\255\001\242\215\003\004' >> "$out"
  write_fixture_sid "$out"
  printf '\114\230\300' >> "$out"
  pad_to "$out" 4176
  write_packet_header_8k_at "$out" 0 40960
  pad_to "$out" 4704
  write_byte "$out" 64
  write_byte "$out" 49
  pad_to "$out" 12384
  write_packet_header_8k_at "$out" 1 40960
  pad_to "$out" 12912
  write_byte "$out" 65
  write_byte "$out" 54
  pad_to "$out" 20592
}

build_8k "$work/normal-8k.crt"
build_16k "$work/normal-16k.crt"
build_16k_single "$work/normal-16k-single.crt"
build_ultimax "$work/normal-ultimax.crt"
build_magic_desk "$work/normal-magic-desk.crt"
build_ocean "$work/normal-ocean.crt"
build_gs3 "$work/normal-gs3.crt"
build_dinamic "$work/normal-dinamic.crt"
build_zaxxon "$work/normal-zaxxon.crt"

[ "$(wc -c < "$work/normal-8k.crt" | tr -d ' ')" -eq 8272 ] ||
  fail 'normal-8k.crt is not 8272 bytes'
[ "$(wc -c < "$work/normal-16k.crt" | tr -d ' ')" -eq 16480 ] ||
  fail 'normal-16k.crt is not 16480 bytes'
[ "$(wc -c < "$work/normal-16k-single.crt" | tr -d ' ')" -eq 16464 ] ||
  fail 'normal-16k-single.crt is not 16464 bytes'
[ "$(wc -c < "$work/normal-ultimax.crt" | tr -d ' ')" -eq 16480 ] ||
  fail 'normal-ultimax.crt is not 16480 bytes'
[ "$(wc -c < "$work/normal-magic-desk.crt" | tr -d ' ')" -eq 24688 ] ||
  fail 'normal-magic-desk.crt is not 24688 bytes'
[ "$(wc -c < "$work/normal-ocean.crt" | tr -d ' ')" -eq 32896 ] ||
  fail 'normal-ocean.crt is not 32896 bytes'
[ "$(wc -c < "$work/normal-gs3.crt" | tr -d ' ')" -eq 525376 ] ||
  fail 'normal-gs3.crt is not 525376 bytes'
[ "$(wc -c < "$work/normal-dinamic.crt" | tr -d ' ')" -eq 131392 ] ||
  fail 'normal-dinamic.crt is not 131392 bytes'
[ "$(wc -c < "$work/normal-zaxxon.crt" | tr -d ' ')" -eq 20592 ] ||
  fail 'normal-zaxxon.crt is not 20592 bytes'

mv -f "$work/normal-8k.crt" "$directory/normal-8k.crt"
mv -f "$work/normal-16k.crt" "$directory/normal-16k.crt"
mv -f "$work/normal-16k-single.crt" "$directory/normal-16k-single.crt"
mv -f "$work/normal-ultimax.crt" "$directory/normal-ultimax.crt"
mv -f "$work/normal-magic-desk.crt" "$directory/normal-magic-desk.crt"
mv -f "$work/normal-ocean.crt" "$directory/normal-ocean.crt"
mv -f "$work/normal-gs3.crt" "$directory/normal-gs3.crt"
mv -f "$work/normal-dinamic.crt" "$directory/normal-dinamic.crt"
mv -f "$work/normal-zaxxon.crt" "$directory/normal-zaxxon.crt"
