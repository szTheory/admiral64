# SID noise vector provenance

`tests/fixtures/sid_noise_vector.h` holds 256 bytes read from `$D41B` by an
authored guest probe under pinned VICE 3.9. The bytes are emulator output
facts. No GPL-licensed VICE or reSID source, data table or binary is copied,
vendored or linked; only the captured byte values and this record are
committed.

## Capture

- Emulator: `x64sc (VICE 3.9)`, ReSID SID engine, MOS6581 model, PAL c64gs
  machine, 63 cycles per line, 312 lines.
- Image: `admiral64-p10-vice:research`, image ID
  `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
- Date: 2026-12-18.
- Command (the probe path is a placeholder; the capture inputs are kept
  outside the public tree):

      x64sc -console -default -model c64gs -basic gs-basic -kernal gs-kernal \
          -chargen 901225-01.u5 -sidengine 1 -sidmodel 0 \
          -sounddev alsa -soundrate 48000 -seed 12345 -jamaction 2 \
          -moncommands moncommands.txt \
          -binarymonitor -binarymonitoraddress ip4://127.0.0.1:6502 \
          -cartcrt probe.crt

  The ALSA default device is a null sink (`pcm.!default { type null }`).
  VICE's `dummy` playback device did not drain its buffer in this environment,
  so `sound_flush` reported "Sound buffer overflow (cycle based)" and reSID was
  never clocked; with the null sink the SID advances per CPU cycle and `$D41B`
  is a live read.
- Probe: an 8 KiB ROML CRT (`C64 CARTRIDGE` header plus one `CHIP` at `$8000`)
  built in the same container shape as the Beacon cartridge. Entry `$8009`.
  Probe CRT SHA-256:
  `0925b8cdc52b354180ff76c7170f820db669f4822ab44c30a3453790e0b0dc34`.
- Executed guest program: 85 bytes, SHA-256
  `d5eb8542ff560865676e02c325f476408b83ab9e0c124e357ad341ac7f71900e`.
  The same bytes are loaded at `$E000` by the core witness.

## Alignment decision

Voice 3 is put into its deterministic origin by the SID TEST bit rather than by
trusting a power-on phase. After the sound subsystem exists, the probe holds
`$D412` at `$08` for a bounded interval well below the 6581 shift-register fade
time, then writes `$80` (noise, gate off). In reSID, TEST high holds the
oscillator accumulator at zero and TEST falling applies exactly one shift to
the seeded LFSR, so the read loop starts from phase zero and from the seed
`0x7FFFFE` shifted once.

The 256 captured bytes match, byte for byte, a per-cycle model with:
seed `0x7FFFFE`, feedback `bit0 = bit22 ^ bit17`, left shift masked to 23 bits,
output taps `20,18,14,11,9,5,2,0` mapped to waveform bits 11..4, a two-cycle
shift pipeline after the rising edge of phase bit 19, and reads at a fixed
14-cycle stride from the TEST-falling point. The model was checked against the
capture; the vector is the authority for these constants and the pipeline. The
TEST pulse is what makes the origin independent of the host sound-device start
up; a probe without it began at a host-scheduled phase that could not be
reproduced.

## Probe and guest base normalization

The ROML probe and the core fixture execute the same instruction byte stream:
`sei`, `cld`, `ldx #$FF`, `txs`, expose the I/O bank with a write of `$37` to
`$0001`, disable the display, sprites and raster IRQ so the VIC never steals a
badline, write the master volume, pulse TEST and release it, program voice 3
for maximum-frequency noise with the gate off, read `$D41B` 256 times into
`$C000..$C0FF`, write two sentinel bytes at `$C100`, and spin.

Every operand is a fixed I/O or RAM address and every branch is relative. The
only base-dependent difference is where the bytes are loaded and where the
entry vectors point: `$8009` behind the cartridge header for the CRT, and
`$E000` with the reset and NMI vectors for the core payload. The comparison is
the 256 `$D41B` read bytes, so that base normalization does not change the
observed path.

## Rights

The committed array is captured emulator output. It contains no owner
firmware, retail ROM image, game file, raw playtest audio or VICE source.
