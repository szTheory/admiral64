"""Exercise the real frontends on the test container's private X display."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as xml

from PIL import Image


PROFILE = Path("/tmp/profile")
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

    ``mode`` selects the exercise: the default Beacon play through, or the
    authored halt cartridge. The cartridge is always installed as Beacon.crt so
    the ES-DE entry and launcher are identical in both modes.
    """
    roms = PROFILE / "ROMs" / "c64gs"
    custom = PROFILE / "ES-DE" / "custom_systems"
    directories = ("saves", "states", "playlists", "remaps", "autoconfig",
                   "logs", "screenshots", "assets")
    for directory in (roms, custom, *(PROFILE / name for name in directories)):
        directory.mkdir(parents=True)
    shutil.copyfile(cartridge, roms / "Beacon.crt")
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
        f'[ "$#" -eq 1 ] && [ "$1" = "{roms}/Beacon.crt" ]\n'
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
    wait_for("ES-DE to invoke the Beacon launcher", lambda: len(lifecycle()) > before)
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
            exercise_halt() if mode == "halt" else exercise()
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
