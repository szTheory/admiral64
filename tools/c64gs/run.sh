#!/bin/sh
set -eu

mode=$1
profile=/tmp/profile
export XDG_CONFIG_HOME=$profile/config XDG_DATA_HOME=$profile/data \
  XDG_CACHE_HOME=$profile/cache XDG_RUNTIME_DIR=$profile/runtime
core=/candidate/admiral64_libretro.so
cartridge=/candidate/beacon.crt
test "$(uname -m)" = x86_64
mkdir -p "$profile/system" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
mkdir -m 700 "$XDG_RUNTIME_DIR"
cmake -S /src -B /tmp/build -DCMAKE_BUILD_TYPE=Release -DA64_BUILD_LIBRETRO=ON
cmake --build /tmp/build --target libretro_abi_test --parallel 2
abi=/tmp/build/libretro_abi_test

if [ "$mode" = stock ]; then
  ln -s /firmware/c64gs "$profile/system/c64gs"
else
  "$abi" emit-cartridge-firmware "$profile/system"
fi

if [ "$mode" = halt ]; then
  # The halting cartridge stops before Beacon wins, so the `cartridge` ABI
  # pre-check (which plays to the win) is deliberately skipped here.
  halting=/tmp/halting.crt
  "$abi" emit-halting-cartridge "$halting"
  sha256sum "$core" "$halting"
  sha1sum "$profile"/system/c64gs/*
  exec xvfb-run -a -s '-screen 0 1024x768x24 -nolisten tcp' \
    python3 /smoke/frontend.py "$core" "$halting" halt
fi

if [ "$mode" = authored ]; then
  # Beacon first, with the same commands, profile and assertions as stock; the
  # authored run adds the 16 KiB fixture in its own isolated profile.
  "$abi" cartridge "$core" "$profile/system" "$cartridge"
  sha256sum "$core" "$cartridge"
  sha1sum "$profile"/system/c64gs/*
  export A64_SMOKE_PROFILE=$profile A64_SMOKE_ROM_NAME=Beacon.crt
  xvfb-run -a -s '-screen 0 1024x768x24 -nolisten tcp' \
    python3 /smoke/frontend.py "$core" "$cartridge"

  # The authored 16 KiB fixture is generated from the committed script, not a
  # candidate member, and runs under its own profile and ROM entry.
  profile16=/tmp/profile16
  cart16=/tmp/fixtures/normal-16k.crt
  mkdir -p /tmp/fixtures
  /src/tools/make-cartridge-fixtures.sh /tmp/fixtures
  export XDG_CONFIG_HOME=$profile16/config XDG_DATA_HOME=$profile16/data \
    XDG_CACHE_HOME=$profile16/cache XDG_RUNTIME_DIR=$profile16/runtime
  export A64_SMOKE_PROFILE=$profile16 A64_SMOKE_ROM_NAME=Normal16.crt
  mkdir -p "$profile16/system" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
  mkdir -m 700 "$XDG_RUNTIME_DIR"
  "$abi" emit-cartridge-firmware-text "$profile16/system"
  "$abi" cartridge-16k "$core" "$cart16"
  sha256sum "$core" "$cart16"
  sha1sum "$profile16"/system/c64gs/*
  printf 'authored16_crt_sha256=%s\n' "$(sha256sum "$cart16" | awk '{ print $1 }')"
  exec xvfb-run -a -s '-screen 0 1024x768x24 -nolisten tcp' \
    python3 /smoke/frontend.py "$core" "$cart16" authored16
fi

"$abi" cartridge "$core" "$profile/system" "$cartridge"
sha256sum "$core" "$cartridge"
sha1sum "$profile"/system/c64gs/*
exec xvfb-run -a -s '-screen 0 1024x768x24 -nolisten tcp' \
  python3 /smoke/frontend.py "$core" "$cartridge"
