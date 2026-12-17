# PAL diagnostic profile

The `admiral64-pal-diagnostic` profile is a small authored C64 machine slice
for checking PAL frame work, guest input, RGB24 output, digital SID audio and
the public libfuturo boundary. It is a diagnostic, not a claim of general C64
compatibility.

## Reproduce the checks

Requirements for the native gate are CMake 3.25 or newer, a C17 compiler, Git,
and CTest (provided by CMake). From a public checkout:

```sh
tools/check-pal.sh
tools/check-pal.sh --public-checkout
tools/check-timing-mutant.sh
```

The first command builds the native target and runs its registered CTest cases
in a task-owned temporary directory. The second clones the current commit with
`git clone --no-local`, verifies the full public history and absence of
`.planning`, `.local` and `.gsd`, then runs that same native gate from the
clean clone. Neither command needs an SDK checkout, firmware image, game file
or consumer build. The timing mutation command changes one BA threshold in its
own temporary source and requires the designated cycle-12 witness to fail.

The SDK package qualification is an optional, separate check. It needs network
access to clone these exact upstream revisions and builds an installed
consumer in temporary storage:

```sh
tools/check-libfuturo.sh --fingerprint-control
```

The check uses libfuturo v0.4.0
(`3fa087b6faada31427d9fd0e1e80ccf378391a80`) and its pinned Nesturbator source
`2338608ab184f040620a30d17756f5e06a42d4e3`. It proves a one-cycle change to
the machine source changes the producer build ID, restoring the original
source restores that ID, and fresh consumers report the same identity from
both the original and moved install prefixes. Producer source and build
directories are hidden before those consumers configure. The installed
package retains the libfuturo license and Nesturbator license and
third-party notices under `share/licenses/`.

The Linux `pal-native` job in `.github/workflows/public-history.yml` runs the
same native and mutation commands with read-only checkout permissions and no
persisted checkout credentials. The native script reports the checked source
revision, CMake/compiler versions, configure/build/CTest seconds and total
native-gate seconds in its log and GitHub step summary. The mutation is timed
in its own CI step.

The earlier public-history-only hosted baseline was 4 seconds for its job and
6 seconds for the full workflow. That predates the emulator build. Phase 1
hosted timing remains pending the first authorized workflow run for the exact
Phase 1 revision; this work does not push a branch or dispatch a workflow to
obtain it.

## Profile contract

| Field | Value |
|---|---|
| Profile / default configuration | `admiral64-pal-diagnostic` / `admiral64-pal-diagnostic-default` |
| API / behavior revision | `1` / `1` |
| Progress and cadence | `LF_TIME_FRAME`; `13684/273` frames per second (985248 guest cycles / 19656 cycles per frame) |
| Work bound | At most one atomic frame per call; zero overshoot; `max_guest_units = UINT32_MAX` |
| Video | Caller-owned RGB24, 384 × 272, 1152 active bytes per row; minimum stride 1152 bytes |
| Audio | Caller-owned interleaved native S16, 48000/1 Hz, mono; maximum 958 scalar samples per frame call |
| Input mask | `0x00001F1F`; sampled at the start of a positive frame advance |
| Content limit | 20,488 bytes; one authored A64D v1 diagnostic payload |
| Writable media extent | `0` (media copy and import are unsupported) |
| Fine guest ticks | Not reported by this SDK profile; cumulative frame work is reported |

The first frame produces 957 audio samples and the next produces 958. Results
report the exact produced scalar count and video extent. For a padded video
stride, the required extent is `(height - 1) * stride + 1152`; row padding is
left untouched. A loaded zero-work call returns without advancing, writing AV
or sampling pending input. Callers must provide disjoint video/audio spans as
required by the libfuturo API; runtime overlap detection is not promised.

Input bits 0–4 map to port 1 and bits 8–12 map to port 2. Within each port the
order is up, down, left, right, fire. The guest reads port 1 at `$DC01`
and port 2 at `$DC00`. Other button bits return
`LF_UNSUPPORTED` and do not replace the pending input. The native machine API
has a keyboard matrix; this SDK input mask does not expose a full C64 keyboard.

## Refusal status and postconditions

| Request | Status | Required postcondition |
|---|---|---|
| Bad record size, null required pointer, empty or malformed/truncated A64D data, or advancing an unloaded instance | `LF_INVALID_ARGUMENT` | No guest progress or output writes. A malformed result record is left untouched; valid run/load results report rejection/current-session metadata. |
| Unknown profile or capability selector | `LF_INVALID_ARGUMENT` | Capability output is initialized to zero. |
| Unsupported configuration, foreign content type, unrecognized same-size payload, unsupported input bit, capability, media or snapshot operation | `LF_UNSUPPORTED` | Pending input, loaded machine session and content/output buffers remain unchanged. Unsupported capability results report zero; a valid load result describes the current session. |
| Work over one frame, content over the profile maximum, or video extent arithmetic overflow | `LF_LIMIT_EXCEEDED` | No guest progress or caller output writes. |
| Video or audio span shorter than the declared complete-frame requirement | `LF_BUFFER_TOO_SMALL` | No guest progress or caller output writes. A stride shorter than one active RGB row is instead `LF_INVALID_ARGUMENT`. |
| Allocator refusal | `LF_RESOURCE_EXHAUSTED` | Create returns no handle; a failed firmware replacement keeps the prior loaded session. |

The installed consumer checks these refusals using the public SDK API, guarded
buffers, fresh and already-running instances, and continuation against an
independent control instance. The profile explicitly refuses all five public
media/snapshot operations: `lf_copy_media`, `lf_import_media`,
`lf_get_snapshot_size`, `lf_capture_snapshot` and `lf_restore_snapshot`.

## Authored diagnostic and limits

The content is generated in memory by the project-authored C fixture generator
in `tests/fixtures/pal_diagnostic.h`; the test does not read or distribute a
firmware dump, game image or captured owner data. Its fixed A64D v1 payload is
an eight-byte header followed by authored 8 KiB BASIC, 8 KiB KERNAL and 4 KiB
character ROM roles. The guest reset program polls both joystick lines and a
keyboard row, exercises CIA timer/interrupt behavior and drives a digital SID
tone. A separate native CTest suite checks device and bus timing boundaries
against literal expectations, and the one-cycle BA mutant must fail at the
named witness.

Current limits are deliberate: the SDK's single content span has no named
multi-ROM firmware-role contract; its input mask cannot express the full
keyboard matrix; and it has no mounted or swappable C64 media contract. This
profile only qualifies the exercised PAL 6510/VIC/CIA and digital SID paths.
It does not establish stock-firmware boot, NTSC behavior, general CPU/device
compatibility, analog SID filter fidelity, save states or game compatibility.
