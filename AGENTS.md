# AGENTS.md — Customizing, Building, and Flashing h1 on the M-VAVE FM-1

This repository (`landgreen/h1`, forked from `jakehandy/h1`) is custom firmware for the **M-VAVE FM-1** synthesizer (JieLi AC791N / `pi32v2` chip), built on the `fm1-base` platform (`base/` submodule).

Use this guide as the reproducible reference for editing, building, testing, and flashing local firmware builds to a USB-connected FM-1 on macOS.

---

## 1. Codebase Map & Firmware Constraints

- **`core/`** — All synth DSP, instruments, UI, and graphics.
  - `core/inst_*.c` — One file per instrument (audio DSP, 240×240 visuals, and `const InstDef` with display name, RGB palette, 4 knob names, 8 algorithm names, and defaults). Example: changing `"COZY"` in `core/inst_cozy.c` renames the first preset.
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
- **Tight flash & SRAM budgets:** ~581 KB app flash slot and ~464 KB packed SRAM (with 8 KB kept spare). Check the size line printed at the end of `./build.sh`.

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
Plug the FM-1 in with a USB **data** cable and run:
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
For non-interactive flashing (only after explicit user confirmation):
```bash
python3 base/tools/fm1_install.py --yes app/build/h1.fwsc
```
- Because h1 includes the Felucca update loader, `fm1_install.py` uses **fast install** (4 KiB sector diffing — only changed sectors are written, usually finishing in ~15 seconds).
- **Do not unplug the USB cable while writing.** Wait until it prints `done: the FM-1 runs FM-1_48100`.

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

- **Sandbox permissions on macOS:**
  - `/usr/bin/python3` is an Apple Xcode CLT shim (reads `/var/db/xcode_select_link`), `fm1_install.py` requires CoreMIDI USB access, and `./build.sh` talks to `~/.colima/default/docker.sock`, `~/.jieli/toolchain`, and `~/fw-AC79_AIoT_SDK`. These commands require running outside the terminal sandbox.
  - Inside the sandbox, prefer native tools (e.g., `grep -ao` instead of `strings`, which is also an Xcode shim).
- **Always confirm before flashing:** Never run `fm1_install.py` (especially with `--yes`) unless the user explicitly asked to flash their FM-1.
- **Keep `git status` clean of stray files:** `.gitignore` already ignores `build/` (including `app/build/`), so local builds leave the working tree clean.
