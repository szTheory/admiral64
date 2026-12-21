#!/bin/sh
# Proves native_cartridge_decode is load-bearing: the 16 KiB ROMH allocation
# gate and the HIRAM-only ROMH read gate each fail at the named
# DECODE_A000_PORT_2 witness when changed by one line. Tracked source is never
# written.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-cartridge-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TRUSTED_MACHINE="$PROJECT_ROOT/src/machine.c"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-cartridge-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-cartridge-mutant: %s\n' "$*" >&2
  exit 1
}

# stage NAME: a source tree of symlinks with its own copy of the machine core.
stage() {
  source_root="$TASK_ROOT/$1-source"
  mkdir -p "$source_root/src"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/version.txt" "$source_root/version.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tests" "$source_root/tests"
  ln -s "$PROJECT_ROOT/tools" "$source_root/tools"
  ln -s "$PROJECT_ROOT/integrations" "$source_root/integrations"
  ln -s "$PROJECT_ROOT/src/cpu6510.c" "$source_root/src/cpu6510.c"
  ln -s "$PROJECT_ROOT/src/sid.c" "$source_root/src/sid.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
  cp "$TRUSTED_MACHINE" "$source_root/src/machine.c"
}

# run_case NAME REGEX: build native_cartridge_test and run only the CTest rows
# matching REGEX; returns the CTest status. The regex lets a fixture mutant run
# native_cartridge_ocean/native_cartridge_gs3 instead of only the decode sweep.
run_case() {
  build="$TASK_ROOT/$1-build"
  log="$TASK_ROOT/$1.log"
  if ! {
    cmake -S "$TASK_ROOT/$1-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
      cmake --build "$build" --target native_cartridge_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$1 did not build"
  fi
  ctest --test-dir "$build" --no-tests=error --verbose --output-on-failure \
    --timeout 10 -R "$2" >"$log" 2>&1
}

# run_open_firmware NAME FIXTURE: build and run only the authored 16 KiB
# first-screen case; returns its status.
run_open_firmware() {
  name=$1
  fixture=$2
  build="$TASK_ROOT/$name-build"
  log="$TASK_ROOT/$name-open.log"
  if ! {
    cmake -S "$TASK_ROOT/$name-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
      cmake --build "$build" --target open_firmware_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$name did not build"
  fi
  "$build/open_firmware_test" --cartridge-16k "$A64_TEST_ROM_DIR" "$fixture" \
    >"$log" 2>&1
}

# mutant NAME ORIGINAL SED_SCRIPT: apply one line and require the named
# DECODE_A000_PORT_2 failure.
mutant() {
  name=$1
  original=$2
  script=$3

  [ "$(grep -Fc -- "$original" "$TRUSTED_MACHINE")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/machine.c"
  sed "$script" "$TRUSTED_MACHINE" >"$mutated"
  changed=$(diff "$TRUSTED_MACHINE" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_case "$name" '^native_cartridge_decode$'; then
    fail "$name: mutant unexpectedly passed native_cartridge_decode"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -F 'FAIL: DECODE_A000_PORT_2' "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the DECODE_A000_PORT_2 witness"
  fi
  printf 'check-cartridge-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F 'FAIL: DECODE_A000_PORT_2' "$log"
}

# mutant_witness NAME ORIGINAL SED_SCRIPT EXPECTED_WITNESS: apply one line and
# require the named native_cartridge_decode failure. The guard, the failure
# message and the trailing grep all use EXPECTED_WITNESS, so a rule cannot pass
# by grepping another rule's witness.
mutant_witness() {
  name=$1
  original=$2
  script=$3
  expected_witness=$4

  [ "$(grep -Fc -- "$original" "$TRUSTED_MACHINE")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/machine.c"
  sed "$script" "$TRUSTED_MACHINE" >"$mutated"
  changed=$(diff "$TRUSTED_MACHINE" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_case "$name" '^native_cartridge_decode$'; then
    fail "$name: mutant unexpectedly passed native_cartridge_decode"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -F "FAIL: $expected_witness" "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the $expected_witness witness"
  fi
  printf 'check-cartridge-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F "FAIL: $expected_witness" "$log"
}

# mutant_fixture_witness NAME REGEX ORIGINAL SED_SCRIPT EXPECTED_WITNESS: apply
# one line and require the named fixture-test failure. The REGEX selects
# native_cartridge_ocean/native_cartridge_gs3, so a latch-removal mutant is
# exercised by the fixture boot rather than only the decode sweep.
mutant_fixture_witness() {
  name=$1
  regex=$2
  original=$3
  script=$4
  expected_witness=$5

  [ "$(grep -Fc -- "$original" "$TRUSTED_MACHINE")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/machine.c"
  sed "$script" "$TRUSTED_MACHINE" >"$mutated"
  changed=$(diff "$TRUSTED_MACHINE" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_case "$name" "$regex"; then
    fail "$name: mutant unexpectedly passed $regex"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -F "FAIL: $expected_witness" "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the $expected_witness witness"
  fi
  printf 'check-cartridge-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F "FAIL: $expected_witness" "$log"
}

# mutant_open_firmware NAME ORIGINAL SED_SCRIPT: apply one line and require the
# named first-screen failure. The baseline for this rule is checked by the
# caller before the mutation.
mutant_open_firmware() {
  name=$1
  original=$2
  script=$3

  [ "$(grep -Fc -- "$original" "$TRUSTED_MACHINE")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/machine.c"
  sed "$script" "$TRUSTED_MACHINE" >"$mutated"
  changed=$(diff "$TRUSTED_MACHINE" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_open_firmware "$name" "$fixture"; then
    fail "$name: mutant unexpectedly passed open_firmware_cartridge_16k"
  fi
  log="$TASK_ROOT/$name-open.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -F 'FAIL: the authored 16 KiB fixture did not print 16K OK on its first screen' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the first-screen witness"
  fi
  printf 'check-cartridge-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F 'FAIL: the authored 16 KiB fixture did not print 16K OK on its first screen' \
    "$log"
}

stage baseline
if ! run_case baseline '^native_cartridge_decode$'; then
  cat "$TASK_ROOT/baseline.log" >&2
  fail 'trusted native_cartridge_decode baseline did not pass'
fi

# A 16 KiB image allocates no ROMH: the boot still qualifies, but $A000 stays
# RAM. Anchor on the preceding memcpy (unique to this site) so the identical
# validation gate in a64_machine_boot_cartridge_image is not also changed.
mutant no-romh-alloc \
  'memcpy(candidate->bus.roml, image->roml.data, A64_ROML_ROM_BYTES);' \
  '/memcpy(candidate->bus.roml, image->roml.data, A64_ROML_ROM_BYTES);/,/if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K) {/{
s/if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K) {/if (0) {/
}'

# ROMH is gated on LORAM as well as HIRAM: only $01 ports 2 and 6 change.
mutant romh-hiram-only \
  'machine->bus.romh != NULL && hiram != 0U' \
  's/machine->bus.romh != NULL && hiram != 0U/machine->bus.romh != NULL \&\& loram != 0U \&\& hiram != 0U/'

# The fixture's $A000 gate depends on the ROMH read. Without it, $A000 falls
# through to BASIC and the fixture prints the failure line, so the named
# first-screen witness must fail.
if [ -z "${A64_TEST_ROM_DIR:-}" ]; then
  fail 'prechange-decode: set A64_TEST_ROM_DIR to the staged open-roms directory'
fi
mkdir -p "$TASK_ROOT/fixtures"
"$PROJECT_ROOT/tools/make-cartridge-fixtures.sh" "$TASK_ROOT/fixtures" ||
  fail 'prechange-decode: the fixture script did not write the authored fixtures'
fixture="$TASK_ROOT/fixtures/normal-16k.crt"
if ! run_open_firmware baseline "$fixture"; then
  cat "$TASK_ROOT/baseline-open.log" >&2
  fail 'trusted open_firmware_cartridge_16k baseline did not pass'
fi

mutant_open_firmware prechange-decode \
  'machine->bus.romh != NULL && hiram != 0U' \
  's/machine->bus.romh != NULL && hiram != 0U/0/'

# A write of 1 must select bank 1. Parenthesizing the masked value before the
# increment makes the same write select bank 2, so the bank-1 witness fails.
# Without the parentheses, `&` binds looser than `+`, so the mutant would
# select bank 0 and the bank-1 witness would still pass.
mutant_witness magic-desk-bank-off-by-one \
  '(size_t)value & cartridge_bank_mask(machine->bus.cartridge_bank_count)' \
  's/(size_t)value & cartridge_bank_mask(machine->bus.cartridge_bank_count)/((size_t)value \& cartridge_bank_mask(machine->bus.cartridge_bank_count)) + 1U/' \
  DECODE_MAGIC_DESK_BANK_1

# The last bank accessor must resolve to the ordered array's last entry. Bank 0
# is selected instead, whose byte at 0x100 is 0x10, so the last-bank witness
# fails without reading past the 24,576-byte bank block.
mutant_witness magic-desk-last-bank \
  '(bus->cartridge_bank_count - 1U)' \
  's/(bus->cartridge_bank_count - 1U)/0U/' \
  DECODE_MAGIC_DESK_LAST_BANK

# Ocean selects by the write value, not the address. Swapping the source makes
# the $DE00 write value 15 select bank 0, so the bank-15 witness fails.
mutant_witness ocean-write-value \
  '? (size_t)value' \
  's/? (size_t)value/? (size_t)address/' \
  DECODE_OCEAN_VALUE

# Ocean mirrors the selected bank at $A000. Selecting the next bank makes the
# post-reset mirror read bank 1 (0x41) instead of bank 0 (0x09), so the mirror
# witness fails.
mutant_witness ocean-romh-mirror \
  ': machine->bus.cartridge_bank_selected;' \
  's/: machine->bus.cartridge_bank_selected;/: machine->bus.cartridge_bank_selected + 1U;/' \
  DECODE_OCEAN_MIRROR

# GS3 selects by the write address, not the value. Reading the value instead
# makes a $DE3F write with value 0 select bank 0, so the address witness fails.
mutant_witness gs3-write-address \
  ': (size_t)address;' \
  's/: (size_t)address;/: (size_t)value;/' \
  DECODE_GS3_ADDRESS

# GS3's $DE40/$DE7F aliases mask to bank 0 and bank 63. A GS3-only 0x7F mask
# keeps seven address bits on the 64-bank path: $DE40 selects 64 and $DE7F
# selects 127, both out of range, so $8000 reads $FF and the $DE40 mirror
# witness fails. The 4/8/16-bank Ocean rows take the else branch and still
# pass, so the Ocean sweep cannot pre-empt the GS3 witness.
mutant_witness gs3-de40-mirror \
  'selected = source & cartridge_bank_mask(bus->cartridge_bank_count);' \
  's/selected = source & cartridge_bank_mask(bus->cartridge_bank_count);/selected = source \& (bus->cartridge_bank_count == 64U ? 0x7FU : cartridge_bank_mask(bus->cartridge_bank_count));/' \
  DECODE_GS3_MIRROR

# A visible I/O-1 read resets the GS3 bank to 0. Disabling the read-reset
# leaves bank 63 selected, so the post-read read-reset witness fails.
mutant_witness gs3-read-reset \
  'if (!is_write && descriptor->io_read_resets_bank != 0U &&' \
  's/if (!is_write && descriptor->io_read_resets_bank != 0U &&/if (!is_write \&\& 0 \&\&/' \
  DECODE_GS3_READ_RESET

# A Dinamic write must not latch: the READ_ADDRESS branch returns on a write.
# Removing that early return lets the write value select a bank, so the decode
# sweep's post-write "bank stays 3" witness fails.
mutant_witness dinamic-write-no-latch \
  'if (is_write) {' \
  's/if (is_write) {/if (0) {/' \
  DECODE_DINAMIC_NO_WRITE_LATCH

# Zaxxon selects ROMH bank 0 or 1 by address bit 12. Forcing the selected bank
# to 0 makes a $9000 read keep bank 0, so the ROMH-select witness fails.
mutant_witness zaxxon-address-bit \
  'selected = ((size_t)address >> descriptor->select_bit) & 1U;' \
  's/selected = ((size_t)address >> descriptor->select_bit) & 1U;/selected = 0U;/' \
  DECODE_ZAXXON_ROMH_SELECT

# Zaxxon mirrors its fixed 4 KiB ROML at $8000-$9FFF. Shifting the second copy
# by one byte breaks the mirror without over-reading, so the mirror witness
# fails on the high half's first byte.
mutant_witness zaxxon-mirror \
  'memcpy(candidate->bus.roml + 4096U, image->roml.data, 4096U);' \
  's/memcpy(candidate->bus.roml + 4096U, image->roml.data, 4096U);/memcpy(candidate->bus.roml + 4095U, image->roml.data, 4096U);/' \
  DECODE_ZAXXON_MIRROR

# The latch-removal fixture mutants run the fixture boot rows, not the decode
# sweep: removing the Ocean value latch breaks the bank-marker loop, and
# removing the GS3 read-reset leaves bank 63 selected after the reset read.
mutant_fixture_witness ocean-value-latch-removed '^native_cartridge_ocean$' \
  '? (size_t)value' \
  's/? (size_t)value/? (size_t)address/' \
  'NATIVE_CARTRIDGE_OCEAN bank marker'

mutant_fixture_witness gs3-read-reset-removed '^native_cartridge_gs3$' \
  'if (!is_write && descriptor->io_read_resets_bank != 0U &&' \
  's/if (!is_write && descriptor->io_read_resets_bank != 0U &&/if (!is_write \&\& 0 \&\&/' \
  'NATIVE_CARTRIDGE_GS3 painted glyph column'

# Removing the Dinamic read latch leaves bank 0 selected, so the fixture's
# bank-1 marker fails after the $DE01 read.
mutant_fixture_witness dinamic-latch-removed '^native_cartridge_dinamic$' \
  'if (is_write) {' \
  's/if (is_write) {/if (1) {/' \
  'NATIVE_CARTRIDGE_DINAMIC bank 1 marker'

# Removing the Zaxxon address-bit select keeps ROMH bank 0 selected, so the
# fixture's bank-1 marker fails after the $9000 read.
mutant_fixture_witness zaxxon-select-removed '^native_cartridge_zaxxon$' \
  'selected = ((size_t)address >> descriptor->select_bit) & 1U;' \
  's/selected = ((size_t)address >> descriptor->select_bit) & 1U;/selected = 0U;/' \
  'NATIVE_CARTRIDGE_ZAXXON ROMH bank 1 marker'
