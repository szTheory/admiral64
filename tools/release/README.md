# admiral64 v0.5.0 (experimental prerelease)

This file records no stock-firmware, frontend or Steam Deck acceptance.
Qualification evidence is listed with the release.

## Scope

- Machine: PAL C64 Games System.
- Content: the Beacon cartridge, a normal 8 KiB cartridge image. Beacon is the
  only game claimed to work. The core accepts other files of its supported
  formats, and no compatibility is claimed for them.
- Controllers: in cartridges the first controller drives C64 joystick port 2
  and the second drives port 1. Cartridges ignore the keyboard.
- Processor: all documented 6510 instructions run. An undocumented one stops
  the machine, and the core sends your frontend an on-screen notice.
- Core: a libretro core for Linux x86_64.

The glibc version the core needs is the highest `GLIBC_x.y` in the version
tables of `candidate/BUILD.txt`. That file also records how the core was built.

No firmware is included. You supply the system ROM `390852-01.u4` and the
character ROM `901225-01.u5`, and place both in the `c64gs/` directory inside
your frontend's system directory. A `.prg` file also needs three generic ROMs
in that same system directory: `basic_generic.rom`, `kernal_generic.rom` and
`chargen_openroms.rom`. No compatibility is claimed for PRG content.

## Sound and timing

The sound here is audible, not chip-faithful: it is modelled to be pleasant and
recognisable, not to match the chip measurement by measurement. This release
changes:

- the three-voice SID, with its pinned noise vector;
- the BA/AEC bus-stall corrections;
- the frame-latched DEN sampled on raster line $30;
- sprite DMA timing.

The remaining limits are:

- unexpanded single-colour sprites;
- sprite collisions are latched in $D01E but raise no interrupt, and $D01F is not modelled;
- no SID filter;
- combined waveforms unmodelled;
- a simplified envelope.

## 1. Check the download

Run this beside the downloaded archive and its `.sha256` file, before you
extract or run anything:

```sh
sha256sum -c admiral64-v0.5.0-linux-x86_64.tar.gz.sha256
```

Then extract and check the files:

```sh
tar -xzf admiral64-v0.5.0-linux-x86_64.tar.gz
cd admiral64-v0.5.0-linux-x86_64
sha256sum -c SHA256SUMS
```

These digests detect damage. They cannot show that an archive and its digest
file were not both replaced, so take the digest from the release itself.

## 2. Install

Choose your frontend's core directory, the content directory for this system
and the core-info directory. All three must exist. Quit the frontend first.

```sh
./install.sh --core-dir DIR --content-dir DIR --core-info-dir DIR
```

The script writes `admiral64_libretro.so` to the core directory, `Beacon.crt`
to the content directory and `admiral64_libretro.info` to the core-info
directory. Files already at those three paths are backed up with the suffix
`.a64-previous`. The `.info` is the libretro core metadata, so the frontend
shows the core name, the supported extensions and the firmware entries.

## 3. Play

1. Load `Beacon.crt` with the admiral64 core.
2. Use the first controller. Beacon reads C64 joystick port 2 only.
3. Press fire (RetroPad B, the south button) to start.
4. Move with the D-pad. Release a direction before you press it again.
5. Guide the spark to the beacon.

## 4. Roll back

Quit the frontend, then run the rollback script with the same directories:

```sh
./rollback.sh --core-dir DIR --content-dir DIR --core-info-dir DIR
```

It restores the backed-up core, cartridge and `.info`, and removes the three
files that did not exist before the install. Keep this extracted bundle until
you no longer need to roll back. It refuses to overwrite a core, cartridge or
`.info` that changed after the install.

## 5. Recover

- **"cannot take the lock".** Another install or rollback holds
  `admiral64-install.lock` in the core directory, or one was killed. When you
  are sure none is running, remove that empty directory.
- **"stray backup exists".** A `.a64-previous` file is in the way and there is
  no install record. It can be your only copy of an earlier file, so look at it
  and move it somewhere safe before you install again.
- **Interrupted install.** Run `rollback.sh` with the same directories, then
  install again.
- **Interrupted rollback.** Run `rollback.sh` again.

## Licenses

admiral64 is licensed Apache-2.0 (`LICENSE`, `NOTICE`). Beacon is MIT
(`candidate/BEACON-LICENSE.txt`). The libretro API header notice is
`candidate/LIBRETRO-LICENSE.txt`. `RIGHTS.md` is the rights review for every
file in this archive.
