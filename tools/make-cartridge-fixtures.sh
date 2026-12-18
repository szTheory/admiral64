#!/bin/sh
set -eu
LC_ALL=C
export LC_ALL

# Writes two authored, rights-cleared CRT fixtures into OUTPUT_DIR. The bytes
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

# The same 8 KiB layout with GAME low, then a second CHIP at $A000 and an
# 8 KiB ROMH payload whose first byte is $02.
build_16k() {
  out=$1
  : > "$out"
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\000\000\000\000\000\000\000\000\000ADMIRAL64' >> "$out"
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$out"
  printf 'CHIP\000\000\040\020\000\000\000\000\200\000\040\000' >> "$out"
  # KERNAL text boot at $8009: $01=$37, $0288=$04 before CINT, IOINIT/CINT,
  # copy the 32-byte $FD30 vector table to $0314, require $A000 == $02 (this
  # image's own ROMH[0]), print the PETSCII line at $8100 through $FFD2, then
  # set the display and SID registers and spin.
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
  printf 'CHIP\000\000\040\020\000\000\000\000\240\000\040\000' >> "$out"
  printf '\002' >> "$out"
  pad_to "$out" 16480
}

build_8k "$work/normal-8k.crt"
build_16k "$work/normal-16k.crt"

[ "$(wc -c < "$work/normal-8k.crt" | tr -d ' ')" -eq 8272 ] ||
  fail 'normal-8k.crt is not 8272 bytes'
[ "$(wc -c < "$work/normal-16k.crt" | tr -d ' ')" -eq 16480 ] ||
  fail 'normal-16k.crt is not 16480 bytes'

mv -f "$work/normal-8k.crt" "$directory/normal-8k.crt"
mv -f "$work/normal-16k.crt" "$directory/normal-16k.crt"
