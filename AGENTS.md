# AGENTS.md — Customizing, Building, and Flashing h1 on the M-VAVE FM-1

This repository (`landgreen/h1`, forked from `jakehandy/h1`) is custom firmware for the **M-VAVE FM-1** synthesizer (JieLi AC791N / `pi32v2` chip), built on the `fm1-base` platform (`base/` submodule).

Use this guide as the reproducible reference for editing, building, testing, and flashing local firmware builds to a USB-connected FM-1 on macOS.

---

## 1. Codebase Map & Firmware Constraints

- **`core/`** — All synth DSP, instruments, UI, and graphics.
  - `core/inst_*.c` — One file per instrument (audio DSP, 240×240 visuals, and `const InstDef` with display name, RGB palette, 4 knob names, 8–9 algorithm names, and defaults). Note: renaming a preset or adding a 9th algorithm may also require updating `tests/knobs.c`, `tests/ninth.c`, or `core/synth.c` (`algo_gain`).
  - `core/synth.c` — Voices, envelopes, LFO, arpeggiator, loop recorder, step sequencer.
  - `core/fx.c` — Tone, echo, and space effects.
  - `core/ui.c` — Button/knob handling, settings pages, HUD, text layout (`fit_text` auto-scales names to fit).
  - `core/gfx.c` — Drawing primitives and built-in stroke font (`glyph()` auto-uppercases `a–z` → `A–Z`; convention is ALL CAPS strings).
- **`app/`** — Thin `fm1-base` device wrapper and `app/fm1.toml` build configuration.
- **`base/`** — `fm1-base` git submodule (platform layer, `base/tools/build.py`, `base/tools/fm1_install.py`, `base/tools/fm1_remote.py`).
- **`tests/`** — Host simulator and unit/fuzz tests (`sh tests/run_tests.sh`, `sh tests/run_fuzz.sh`).
- **`docs/ARCHITECTURE.md`** — Deep dive into threading, second-core rules, and drawing budget.

### Hard Constraints in `core/`
`./build.sh` enforces these automatically and fails the build if violated:
- **Portable C99, no `libc`, no `malloc`.**
- **Single-precision floats only (`f32`, `1.0f`).** No `double` arithmetic (build rejects soft-double routines).
- **No direct hardware register access** outside `app/hw/` (register-access check enforced by `build.py`).
- **Two-core safety (`cpu2 = true`):** An instrument's `render()` callback may only write to its own `Voice` and output buffer, never shared state read by other voices.
- **Tight flash & SRAM budgets:** **581,564 B** (`0x8DFBC`) app flash slot and **475,136 B** packed SRAM (with 8,192 B kept spare). Check the `image ...; SRAM ...` line printed at the end of `./build.sh`.
  - **If a build fails with `image ... exceeds the app slot`:** Mark visual/drawing functions with `SMALL` (`__attribute__((minsize))`) and drawing helpers with `APART` (`__attribute__((minsize, noinline))`) from `core/internal.h` so they compile for size instead of `-O2` (zero audio impact). `unity_opt = "z"` is already set in `app/fm1.toml` (the platform at `-Oz`).
  - **Never put `SMALL`/`APART` on a `render`:** at minsize every `tsin`/`noise_s` in its sample loop becomes a real function call, per sample, per voice. A sound that must be built small uses `SNUG` instead, and its loop may call only `H1_HOT` helpers (`tsin`, `noise_s`, `rng_next`, `softclip`, `saw_bl`, `pulse_bl`, `blep`), which are always inlined; anything else (`smooth01`, `exp2fx`, `svf_set`…) is computed once per block, before the loop. HERMOSA's and PIPPA's algorithms are `SNUG`. Check with `grep -A400 '^growl_render:' app/build/h1.dis | grep call`.

---

## 2. One-Time macOS Setup (Reproducible From Scratch)

The FM-1's JieLi `pi32v2/bin/clang` compiler only ships as **Linux `x86_64`** binaries, so `base/tools/build.py` automatically runs it inside a Docker container (`debian:bookworm-slim`, `--platform linux/amd64`).

1. **Clone with submodules:**
   ```bash
   git clone --recurse-submodules https://github.com/landgreen/h1.git
   cd h1
   ```

2. **Install Python dependencies** (`mido` + `python-rtmidi` for USB-MIDI flashing; `Pillow` for font generation):
   ```bash
   pip3 install --user mido python-rtmidi Pillow
   ```

3. **Install FriBiDi** (required for Pillow's `libraqm` font shaping):
   ```bash
   brew install fribidi
   ```
   > **Gotcha:** Pillow's macOS wheel statically bundles `libraqm`/`harfbuzz` but dynamically loads `libfribidi` at runtime. Without `fribidi`, `base/tools/gen_font.py` fails with `KeyError: 'setting text direction, language or font features is not supported without libraqm'`. (On Linux: `sudo apt-get install -y libfribidi0`.)

4. **Install and start a Docker runtime** (Colima or Docker Desktop):
   ```bash
   brew install colima docker
   colima start
   ```
   *(After a Mac reboot, run `colima start` once before building.)*

5. **Download the JieLi Linux toolchain** (installs to `~/.jieli/toolchain`):
   ```bash
   ./base/tools/get_toolchain.sh
   ```

6. **Clone the JieLi AC79 SDK** (needed for `uboot.boot`, `cfg_tool.bin`, and `eq_cfg_hw.bin` during `.fwsc` packaging):
   ```bash
   git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
     https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
   ```

7. **Optional — add environment variables to `~/.zshrc`:**
   ```bash
   export JIELI_TOOLCHAIN="$HOME/.jieli/toolchain"
   export AC79_SDK="$HOME/fw-AC79_AIoT_SDK"
   ```

---

## 3. Day-to-Day Workflow: Edit → Test → Build → Flash

### Step 1: Edit firmware code
Make changes in `core/` (or `app/`). Keep changes compliant with the C99 / `f32` / memory constraints above.

### Step 2: (Optional) Run host simulator & tests
Compiles natively on macOS with `cc` (no Docker or JieLi SDK required):
```bash
./build.sh --host
sh tests/run_tests.sh
```

### Step 3: Build `app/build/h1.fwsc`
Make sure Colima/Docker is running (`colima status` / `colima start`), then build:
```bash
JIELI_TOOLCHAIN="$HOME/.jieli/toolchain" AC79_SDK="$HOME/fw-AC79_AIoT_SDK" ./build.sh
```
- **Output:** `app/build/h1.fwsc` (dev build identity `FM-1_48100`; incremental builds take ~9–15 seconds).
- **Release build (optional):** `./build.sh --release X.Y.Z` → `app/build/h1-X.Y.Z.fwsc` (identity `FM-1_481XXYYZZ`).
- **Single-core build (if debugging second-core issues):** `FM1B_CPU2=0 ./build.sh`.
- **Sanity check:** If you want to verify a string or symbol change made it into the binary, check `app/build/h1.bin` directly (e.g., `grep -ao "HERMOSA" app/build/h1.bin`).

### Step 4: Verify USB-MIDI connection to the FM-1
**Power the FM-1 ON** and connect it with a USB **data** cable (when powered off, USB only charges the battery and no MIDI port appears). Close any DAW or browser tab holding the `h1 FM-1` MIDI port, then run:
```bash
python3 base/tools/fm1_install.py --info
```
Expected output when running h1:
```text
FM-1_48100  [running]  port: h1 FM-1
```
(Stock release h1 v0.4.0 reports `FM-1_481000400`.)

### Step 5: Flash the FM-1 over USB-MIDI
```bash
python3 base/tools/fm1_install.py app/build/h1.fwsc
```
For non-interactive terminals/agents (required because `fm1_install.py` reads `y/N` from stdin and cancels on EOF — **only run after explicit user confirmation**):
```bash
python3 base/tools/fm1_install.py --yes app/build/h1.fwsc
```
- Because h1 includes the Felucca update loader, `fm1_install.py` uses **fast install** (4 KiB sector diffing — only changed sectors are written, usually finishing in ~15–25 seconds).
- **Do not unplug the USB cable or turn off the FM-1 while writing.** Wait until it prints `done: the FM-1 runs FM-1_48100`.

---

## 4. Alternative: Cloud Builds via GitHub Actions

If Docker or the local toolchain isn't available, pushing to `main` (or opening a PR) on the fork triggers `.github/workflows/ci.yml`, which builds `app/build/h1.fwsc` on Ubuntu and uploads it as the `h1-dev-build` artifact:
```bash
gh run download -n h1-dev-build -D app/build
python3 base/tools/fm1_install.py app/build/h1.fwsc
```

---

## 5. Debugging & Recovery

- **Read crash logs from the FM-1** (`crash_history = true` is enabled in `app/fm1.toml`):
  ```bash
  python3 base/tools/fm1_remote.py crashes
  ```
- **Interrupted flash:** Replug USB and re-run `fm1_install.py` — the FM-1 stays in update mode and resumes where it stopped.
- **Boot crash loop:** After two failed starts, h1 automatically boots into **SAFE MODE** (no sound, USB stays active so you can reflash).
- **Unresponsive device (hard recovery):** Hold **REC** while turning the FM-1 on to enter the chip's un-erasable ROM bootloader, then recover via <https://thefirmwarehub.com/tools/rescue/>.

---

## 6. Notes for AI Agents Working in This Repo

- **Sandbox & permission requirements on macOS:**
  - The following commands **must run outside the terminal sandbox (`BypassSandbox: true`)** because `/usr/bin/python3` is an Apple Xcode CLT shim (reads `/var/db/xcode_select_link`), CoreMIDI requires host USB access, and Docker/SDK live outside the workspace:
    - `JIELI_TOOLCHAIN=/Users/rosslandgreen/.jieli/toolchain AC79_SDK=/Users/rosslandgreen/fw-AC79_AIoT_SDK ./build.sh` (talks to `~/.colima/default/docker.sock`, `~/.jieli/toolchain`, `~/fw-AC79_AIoT_SDK`)
    - `python3 base/tools/fm1_install.py --info` and `python3 base/tools/fm1_install.py --yes app/build/h1.fwsc` (CoreMIDI USB access)
    - `python3 base/tools/fm1_remote.py ...` (CoreMIDI USB access)
    - `colima start` / `colima status` (accesses `~/.colima` and macOS Virtualization framework)
    - `brew install ...`, `pip3 install ...`, `git fetch` (network / `/usr/local` / `.git/FETCH_HEAD`)
  - Keep read-only repo inspection (`git status`, `git diff`, `grep -ao`) inside the sandbox. Prefer `grep -ao` over `strings` (which is also an Xcode CLT shim).
- **Standard flash sequence when the user asks to flash:**
  1. Run `git status -sb; git diff --stat` (sandboxed) to see what changed.
  2. Run `./build.sh` (unsandboxed, with `JIELI_TOOLCHAIN` and `AC79_SDK` set) and confirm `image <= 581,564 B` and all checks print `ok`. Note: `FM1B_BUILD` hash doesn't always change on `core/`-only edits; check `h1.bin` size or `grep -ao` if verifying a change.
  3. Run `python3 base/tools/fm1_install.py --info` (unsandboxed) to confirm the FM-1 is powered on and connected.
  4. Run `python3 base/tools/fm1_install.py --yes app/build/h1.fwsc` (unsandboxed) and wait for `done: the FM-1 runs FM-1_48100`.
- **Always confirm before flashing:** Never run `fm1_install.py` (especially with `--yes`) unless the user explicitly asked to flash their FM-1.
- **Keep `git status` clean of stray files:** `.gitignore` already ignores `build/` (including `app/build/`), so local builds leave the working tree clean.
