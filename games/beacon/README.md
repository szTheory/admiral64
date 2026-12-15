# Beacon

Beacon is an original C64 Games System homebrew by the admiral64 project. Its
8 KiB ROML image and its hand-drawn uppercase character set are assembled from
the source in this directory. It includes no stock firmware, third-party code,
or third-party game assets.

## Build

With cc65's `ca65` and `ld65` on `PATH`, run:

```sh
python3 games/beacon/build.py /tmp/beacon.crt
```

The script assembles into a temporary directory, links an 8 KiB ROML image,
and writes a normal type-0 CRT with one bank at `$8000`. Build output is
deterministic for a fixed source and toolchain. Temporary object and binary
files are removed automatically.

## Play

The title screen shows `BEACON` and `FIRE TO START`. Port 2 fire starts the
game. The port 2 D-pad moves the spark one cell per press. Release a direction
before pressing it again. Guide the white spark from `(2, 5)` to the yellow
beacon at `(6, 2)`. Reaching it displays `YOU WIN` and plays a short SID tone.
The text, player, beacon, and floor use a charset copied into RAM at startup,
so the game does not need character-ROM glyphs.

## License

The source and generated cartridge are available under the MIT License in
`LICENSE`.
