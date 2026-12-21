"""Exercise the real frontends on the test container's private X display."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as xml

from PIL import Image


PROFILE = Path(os.environ.get("A64_SMOKE_PROFILE", "/tmp/profile"))
ROM_NAME = os.environ.get("A64_SMOKE_ROM_NAME", "Beacon.crt")
LOGS = PROFILE / "logs"
SHOTS = PROFILE / "screenshots"
PCM = PROFILE / "audio.raw"
ES_DE = "/opt/squashfs-root/AppRun"


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True,
                          timeout=5).stdout.strip()


def wait_for(description, condition):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        result = condition()
        if result:
            return result
        time.sleep(0.15)
    raise RuntimeError(f"timed out waiting for {description}")


def window(name):
    try:
        return run("xdotool", "search", "--onlyvisible", "--name", name).splitlines()[-1]
    except (subprocess.CalledProcessError, IndexError):
        return None


def focus(name):
    selected = wait_for(name, lambda: window(name))
    run("xdotool", "windowfocus", "--sync", selected)


def key(name, hold=150):
    run("xdotool", "keydown", name, "sleep", str(hold / 1000), "keyup", name)
    time.sleep(0.15)


def setup(core, cartridge, mode="play"):
    """Prepare the ES-DE and RetroArch profile for one smoke run.

    ``mode`` selects the exercise: the default Beacon play through, the authored
    halt cartridge, or the authored 16 KiB fixture. ``A64_SMOKE_PROFILE`` and
    ``A64_SMOKE_ROM_NAME`` isolate each run, so the Beacon and 16 KiB entries
    never share configuration, logs or audio.
    """
    roms = PROFILE / "ROMs" / "c64gs"
    custom = PROFILE / "ES-DE" / "custom_systems"
    directories = ("saves", "states", "playlists", "remaps", "autoconfig",
                   "logs", "screenshots", "assets")
    for directory in (roms, custom, *(PROFILE / name for name in directories)):
        directory.mkdir(parents=True)
    shutil.copyfile(cartridge, roms / ROM_NAME)
    settings = {
        "system_directory": PROFILE / "system",
        "savefile_directory": PROFILE / "saves",
        "savestate_directory": PROFILE / "states",
        "playlist_directory": PROFILE / "playlists",
        "content_history_path": PROFILE / "playlists/content_history.lpl",
        "content_favorites_path": PROFILE / "playlists/content_favorites.lpl",
        "input_remapping_directory": PROFILE / "remaps",
        "joypad_autoconfig_dir": PROFILE / "autoconfig",
        "core_options_path": PROFILE / "config/retroarch-core-options.cfg",
        "screenshot_directory": SHOTS,
        "log_dir": LOGS,
        "assets_directory": PROFILE / "assets",
        "history_list_enable": "false",
        "config_save_on_exit": "false",
        "auto_overrides_enable": "false",
        "auto_remaps_enable": "false",
        "input_autodetect_enable": "false",
        "input_driver": "x",
        "input_libretro_device_p1": 1,
        "input_player1_b": "z",
        "input_player1_up": "up",
        "input_player1_down": "down",
        "input_player1_left": "left",
        "input_player1_right": "right",
        "input_screenshot": "f8",
        "input_reset": "f10",
        "input_exit_emulator": "escape",
        "quit_press_twice": "false",
        "audio_driver": "alsa",
        "audio_device": "a64_capture",
        "video_driver": "gl",
        "video_gpu_screenshot": "false",
        "video_message_enable": "false",
        "video_smooth": "false",
        "menu_driver": "rgui",
    }
    (PROFILE / "retroarch.cfg").write_text(
        "".join(f'{setting} = "{value}"\n' for setting, value in settings.items())
    )
    (PROFILE / "alsa.conf").write_text(
        'pcm.null { type null }\n'
        f'pcm.a64_capture {{ type file slave.pcm "null" file "{PCM}" format "raw" }}\n'
    )
    launcher = PROFILE / "launch"
    launcher.write_text(
        '#!/bin/sh\n'
        'set -eu\n'
        f'[ "$#" -eq 1 ] && [ "$1" = "{roms}/{ROM_NAME}" ]\n'
        f'echo launch >> "{LOGS}/lifecycle"\n'
        'status=0\n'
        f'ALSA_CONFIG_PATH="{PROFILE}/alsa.conf" '
        f'/usr/bin/retroarch --verbose --config "{PROFILE}/retroarch.cfg" '
        f'-L "{core}" "$1" >> "{LOGS}/retroarch.log" 2>&1 || status=$?\n'
        f'echo "quit $status" >> "{LOGS}/lifecycle"\n'
        'exit "$status"\n'
    )
    launcher.chmod(0o700)
    systems = xml.Element("systemList")
    system = xml.SubElement(systems, "system")
    for name, value in (
        ("name", "c64gs"), ("fullname", "Commodore 64 Games System"),
        ("path", str(roms)), ("extension", ".crt"),
        ("command", f"{launcher} %ROM%"), ("platform", "c64"), ("theme", "c64"),
    ):
        xml.SubElement(system, name).text = value
    xml.ElementTree(systems).write(custom / "es_systems.xml", encoding="utf-8")


def screenshot():
    key("F8")
    shot = wait_for(
        "a RetroArch screenshot", lambda: next(iter(SHOTS.glob("*.png")), None)
    )
    with Image.open(shot) as png:
        image = png.convert("RGB")
    shot.unlink()
    if image.size != (384, 272):
        raise RuntimeError(f"expected native-size screenshot, got {image.size}")
    return image


def pixel(image, row, column, glyph_x, glyph_y):
    return image.getpixel((32 + column * 8 + glyph_x, 36 + row * 8 + glyph_y))


def is_title(image):
    return (pixel(image, 2, 17, 2, 0) == (202, 205, 90)
            and pixel(image, 21, 22, 2, 0) == (103, 185, 180))


def require(condition, description):
    if not condition:
        raise RuntimeError(description)
    print(f"PASS: {description}", flush=True)


def lifecycle():
    path = LOGS / "lifecycle"
    return path.read_text().splitlines() if path.exists() else []


def launch(from_system_view=False):
    focus(r"^ES-DE")
    before = len(lifecycle())
    if from_system_view:
        key("Return")
        time.sleep(1)
    key("Return")
    wait_for("ES-DE to invoke the cartridge launcher",
             lambda: len(lifecycle()) > before)
    focus(r"^RetroArch")


def quit_to_es_de(runs):
    expected = ["launch", "quit 0"] * runs
    for _ in range(3):
        if lifecycle() == expected:
            break
        if window(r"^RetroArch"):
            focus(r"^RetroArch")
            key("Escape")
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            if lifecycle() == expected:
                break
            time.sleep(0.15)
    require(lifecycle() == expected, f"RetroArch launch and quit status matches run {runs}")
    focus(r"^ES-DE")


def exercise():
    launch(from_system_view=True)
    require(is_title(screenshot()), "ES-DE launches Beacon to the rendered title")
    wait_for("RetroArch audio delivery", lambda: PCM.exists() and PCM.stat().st_size > 0)
    require(not any(PCM.read_bytes()), "title audio is silent")
    key("z")
    image = screenshot()
    require(pixel(image, 11, 14, 3, 2) == (255, 255, 255)
            and pixel(image, 8, 18, 3, 2) == (202, 205, 90),
            "isolated RetroPad fire displays the spark and beacon")
    key("Right", hold=350)
    moved = screenshot()
    require(pixel(moved, 11, 15, 3, 2) == (255, 255, 255)
            and screenshot().tobytes() == moved.tobytes()
            and not any(PCM.read_bytes()),
            "one held direction moves one cell and release holds position")
    for direction in ("Right",) * 3 + ("Up",) * 3:
        key(direction)
    require(pixel(screenshot(), 17, 17, 1, 0) == (202, 205, 90),
            "RetroPad directions reach the visible win")
    wait_for("RetroArch win PCM", lambda: any(PCM.read_bytes()))
    print("PASS: RetroArch delivers the win tone to a virtual audio output", flush=True)
    key("F10")
    require(is_title(screenshot()), "RetroArch reset restores the title")
    quit_to_es_de(1)
    launch()
    require(is_title(screenshot()), "ES-DE cold-relaunches Beacon")
    quit_to_es_de(2)
    launch_message = 'Launching game "Beacon" from system "Commodore 64 Games System (c64gs)"'
    require((LOGS / "es-de.log").read_text().count(launch_message) == 2,
            "both launches use the Commodore 64 Games System entry")


HALT_NOTICE = "CPU halted on undocumented opcode $02 at $8035"


def stereo_pcm():
    """True when both interleaved 16-bit channels carry a nonzero sample.

    The capture is raw S16_LE stereo, so each frame is four bytes: the left
    pair then the right pair. Check the two pairs separately rather than any
    nonzero byte, so a silent channel cannot pass on the other channel's audio.
    """
    data = PCM.read_bytes()
    if len(data) < 4:
        return False
    left = data[0::4]
    left_high = data[1::4]
    right = data[2::4]
    right_high = data[3::4]
    return (any(low | high for low, high in zip(left, left_high))
            and any(low | high for low, high in zip(right, right_high)))


def exercise_authored16():
    """Launch the authored 16 KiB fixture and require its first screen and PCM.

    The fixture is a KERNAL text boot that prints "16K OK". Columns 0 and 4 are
    authored glyphs and column 3 is a blank space; the failure line "16K NO"
    leaves column 4 blank, so the three cells together prove the success path.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) != (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) == (255, 255, 255),
            "ES-DE launches the 16 KiB fixture to its 16K OK first screen")
    wait_for("RetroArch 16 KiB audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the 16 KiB launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_ultimax():
    """Launch the authored Ultimax fixture and require its first screen and PCM.

    The fixture boots from its ROMH reset vector and paints the same authored
    "16K OK" screen as the 16 KiB fixture, because the authored text firmware
    defines only those glyphs. Columns 0 and 4 are authored glyphs and column 3
    is a blank space; the failure line "16K NO" leaves column 4 blank, so the
    three cells together prove the success path.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) != (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) == (255, 255, 255),
            "ES-DE launches the Ultimax fixture to its 16K OK first screen")
    wait_for("RetroArch Ultimax audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the Ultimax launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_magic_desk():
    """Launch the authored Magic Desk fixture and require its bank cells and PCM.

    The fixture selects banks 0, 1 and 2 through the write-only $DE00 latch and
    copies each bank's $8200 screen code into $0400-$0402. Bank 0 is $31 and
    bank 2 is $36 (both glyphs), while bank 1 is $20 (a blank space), so the
    three cells together prove the latch selected each bank in turn.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 1, 3, 2) != (255, 255, 255)
            and pixel(image, 0, 2, 3, 2) == (255, 255, 255),
            "ES-DE launches the Magic Desk fixture to its three bank cells")
    wait_for("RetroArch Magic Desk audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the Magic Desk launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_dinamic():
    """Launch the authored Dinamic fixture and require its bank cells and PCM.

    The fixture selects banks 0, 1, 15 and 0 through a read of $DE00-$DE0F and
    copies each bank's $8201 screen code into $0400-$0403. The four codes are
    authored glyphs and column 4 is the cleared control, so the four lit cells
    together prove the read latch selected each bank in turn.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 1, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 2, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) != (255, 255, 255),
            "ES-DE launches the Dinamic fixture to its four bank cells")
    wait_for("RetroArch Dinamic audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the Dinamic launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_ocean():
    """Launch the authored Ocean fixture and require its bank cells and PCM.

    The fixture writes bank values 0-3 to $DE00 and copies each bank's $8201
    screen code into $0400-$0403. The four codes are authored glyphs and column
    4 is the cleared control, so the four lit cells together prove the write
    latch selected each bank in turn.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 1, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 2, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) != (255, 255, 255),
            "ES-DE launches the Ocean fixture to its four bank cells")
    wait_for("RetroArch Ocean audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the Ocean launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_gs3():
    """Launch the authored GS3 fixture and require its bank cells and PCM.

    The fixture selects banks by write address ($DE00, $DE05, $DE3F) and then
    reads $DE00 to reset to bank 0, copying each selected bank's $8201 screen
    code into $0400-$0403. The four codes are authored glyphs and column 4 is
    the cleared control, so the four lit cells prove both the address latch and
    the read reset.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 1, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 2, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) != (255, 255, 255),
            "ES-DE launches the GS3 fixture to its four bank cells")
    wait_for("RetroArch GS3 audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the GS3 launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_zaxxon():
    """Launch the authored Zaxxon fixture and require its bank cells and PCM.

    The fixture reads $8000 and $9000 to select ROMH banks 0 and 1 by address
    bit 12, then repeats, copying each selected bank's $A201 screen code into
    $0400-$0403. The four codes are authored glyphs and column 4 is the cleared
    control, so the four lit cells prove the read-address selection.
    """
    launch(from_system_view=True)
    image = screenshot()
    require(pixel(image, 0, 0, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 1, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 2, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 3, 3, 2) == (255, 255, 255)
            and pixel(image, 0, 4, 3, 2) != (255, 255, 255),
            "ES-DE launches the Zaxxon fixture to its four bank cells")
    wait_for("RetroArch Zaxxon audio delivery",
             lambda: PCM.exists() and stereo_pcm())
    require(stereo_pcm(),
            "RetroArch delivers nonzero stereo PCM to both channels")
    launch_message = (f'Launching game "{Path(ROM_NAME).stem}" from system '
                      f'"Commodore 64 Games System (c64gs)"')
    require((LOGS / "es-de.log").read_text().count(launch_message) == 1,
            "the Zaxxon launch uses the Commodore 64 Games System entry")
    quit_to_es_de(1)


def exercise_halt():
    """Launch the halting cartridge and require its notice in the core log."""
    launch(from_system_view=True)
    log = LOGS / "retroarch.log"
    # The cartridge waits for fire and a raster line before halting, so a single
    # early press can land before the program is listening. Re-press up to ten
    # times rather than making the smoke timing-flaky.
    for _ in range(10):
        key("z")
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            if HALT_NOTICE in log.read_text(errors="replace"):
                require(True, f"captured core log names the halt: {HALT_NOTICE}")
                quit_to_es_de(1)
                return
            time.sleep(0.15)
    raise RuntimeError(f"core log never reported: {HALT_NOTICE}")


def main():
    core, cartridge, *rest = sys.argv[1:]
    mode = rest[0] if rest else "play"
    setup(core, cartridge, mode)
    print(run(ES_DE, "--home", str(PROFILE), "--version"), flush=True)
    print(run("retroarch", "--version").splitlines()[1], flush=True)
    es_log_path = LOGS / "es-de.log"
    with es_log_path.open("w") as es_log:
        es = subprocess.Popen(
            [ES_DE, "--home", str(PROFILE), "--no-update-check", "--no-splash", "--debug"],
            env={**os.environ, "SDL_AUDIODRIVER": "dummy"},
            stdout=es_log, stderr=subprocess.STDOUT,
        )
        try:
            wait_for(
                "ES-DE startup",
                lambda: "Application startup time:" in es_log_path.read_text(),
            )
            if mode == "halt":
                exercise_halt()
            elif mode == "authored16":
                exercise_authored16()
            elif mode == "ultimax":
                exercise_ultimax()
            elif mode == "magic-desk":
                exercise_magic_desk()
            elif mode == "dinamic":
                exercise_dinamic()
            elif mode == "ocean":
                exercise_ocean()
            elif mode == "gs3":
                exercise_gs3()
            elif mode == "zaxxon":
                exercise_zaxxon()
            else:
                exercise()
        finally:
            if es.poll() is None:
                es.terminate()
                try:
                    es.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    es.kill()
                    es.wait()


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"frontend smoke: {error}", file=sys.stderr)
        if isinstance(error, subprocess.CalledProcessError):
            print(error.stderr, file=sys.stderr)
        print(f"launcher lifecycle: {lifecycle()}", file=sys.stderr)
        for log in sorted(LOGS.glob("*.log")):
            print(f"--- {log.name} ---", file=sys.stderr)
            print("\n".join(log.read_text(errors="replace").splitlines()[-35:]),
                  file=sys.stderr)
        sys.exit(1)
