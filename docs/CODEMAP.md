# Code map

A quick "where does what live" for this fork of h1 (custom firmware for the M-VAVE FM-1). For *why* things
are built the way they are, read [ARCHITECTURE.md](ARCHITECTURE.md); for build/flash steps, [AGENTS.md](../AGENTS.md).

## The big picture

```mermaid
flowchart LR
    subgraph Device["FM-1 hardware (app/ + base/)"]
        Panel["keys · buttons · encoders<br/>MIDI in (USB/TRS)"]
        Screen["240×240 LCD"]
        Spk["speaker · USB audio (10 ch)"]
        Flash["flash: state + loop ring"]
    end
    subgraph Core["core/ — portable C99, no libc, no malloc"]
        UI["ui.c<br/>controls, pages, overlays,<br/>LEDs, screen diffing"]
        Q(["event queue<br/>eng_post()"])
        ENG["synth.c<br/>voices, env, LFO, arp,<br/>loop + step sequencer, layers, mix"]
        INST["inst_*.c<br/>16 instruments:<br/>sound + picture"]
        FX["fx.c<br/>tone · echo · space"]
        GFX["gfx.c<br/>lines, discs, glow, font"]
        STATE["h1.c<br/>saved state, versions,<br/>defaults, names"]
    end
    Panel -->|h1_key / h1_button / h1_encoder / h1_midi| UI
    UI --> Q --> ENG
    ENG -->|block · note · render · post| INST
    ENG --> FX --> Spk
    UI -->|draw(Vis)| INST
    INST --> GFX
    UI -->|h1_present: changed tiles only| Screen
    STATE <--> Flash
```

Two threads: **`h1_render`** runs in the audio interrupt (synth → instruments' `render`/`post` → fx →
limiter). Everything else (**`h1_key`, `h1_button`, `h1_encoder`, `h1_frame`**) runs in the main loop
(ui → instruments' `draw`). They talk only through the lock-free queue in `synth.c` and a read-only
snapshot (`Vis`) the engine publishes for the picture. A second CPU core may render every other voice,
so an instrument's `render` must only write its own `Voice` and output buffer.

## Top level

| Path | What it is |
|---|---|
| `core/` | **The whole firmware.** Everything you hear and see. Same files build for device, host simulator and browser (wasm). |
| `app/` | Thin device wrapper on fm1-base: `app.c` (panel SPI, loop-save ring in flash, SysEx loop export, screen-reader text), `fm1.toml` (build config: flash/RAM layout, second core, crash log), `words.tsv` (screen-reader pronunciations). |
| `base/` | **fm1-base** git submodule: the platform (boot, USB, MIDI, flash, second core) and `tools/` (`build.py`, `fm1_install.py`, `fm1_remote.py`, `get_toolchain.sh`). Don't edit; it's upstream. |
| `port/host/main.c` | Script runner (`build/h1host`): drive the core from a text script, write `.ppm` screenshots and `.wav` audio. Best place to see art changes without flashing. |
| `port/rfm1/rfm1.c` | The core as WebAssembly for the [browser simulator](https://github.com/jakehandy/fm1-browser-simulator). |
| `tests/` | Host tests (C files + `.txt` scripts for the device app in fm1-base's simulator). `run_tests.sh`, `run_fuzz.sh`. |
| `tools/` | `build_host.sh`, `build_rfm1.sh`, `h1_loop_mid.py` (loop SysEx → .mid), `h1_stems.py` (split 10-ch USB recordings), `guide_media.py`, `hub_card.py`, `samples/` (cuts the CC0 recordings into `smp_data.c` / `plunk_data.c`). |
| `docs/` | `ARCHITECTURE.md` (deep dive), `RESEARCH.md` (hardware notes), `SAMPLES.md` (recording credits), `RELEASE-CHECKLIST.md`, `h1-manual.html/.pdf` (the printed gift manual), `img/`. |
| `dist/h1.rfm1` | Prebuilt browser-simulator build (upstream's; not rebuilt by `./build.sh`). |
| `build.sh` | `./build.sh` → `app/build/h1.fwsc` (device). `./build.sh --host` → `app/build/host/h1_host`. `--release X.Y.Z` for a release package. |

## core/, file by file

| File | Lines | Owns |
|---|---:|---|
| `h1.h` | 150 | **Public API** the ports call: input, `h1_render`, `h1_frame`, presenting, LEDs, saved state, loop blobs, introspection. |
| `internal.h` | 380 | Shared types and limits: `Voice`, `InstParams`, `H1State` (saved, version 9), `Layer`, `InstDef`, `Blk`, `Vis`, `PART()` packing, `KNOBS()`, cue list, `SMALL`/`APART` size attributes (drawing only, never a `render`), `EGGS_ON`. Start here. |
| `synth.c` | 2,600 | The engine. Event queue → voices (allocation, velocity, glide, declick) → arpeggiator → metronome & cues → loop recorder (2,048 events, 1–128 bars) → layers (16, each with its own knobs/ENV/LFO) → step sequencer (64 steps × 8 notes) → SONG parts → the block loop (per-instrument mix, `post`, instrument volume, one FX chain, look-ahead limiter) → USB stems → CPU guard. Also `algo_gain[][]` (per-algorithm loudness trims). |
| `ui.c` | 1,730 | Every control's meaning (`pages[]` table: FX, KEYS, ENV, LFO, GLOBAL, ARP, SEQ, MIDI, SETUP, PLAY), button holds (`holds()`), the layer view, toasts, name flash, knob strip (HUD), volume ring, palette, **key LEDs** (`h1_key_leds`: PLAYED, SEQ or SCALE), screen diffing (`h1_present*`). |
| `h1.c` | 410 | Defaults (`inst_default`, `knobs_default`), saved-state load for every old version (4, 5, 6, 8, 9), names for ports, the loop blob API. |
| `fx.c` | 160 | TONE (tilt), ECHO (tempo-synced, int16 buffer), SPACE (reverb). |
| `gfx.c` / `gfx.h` | 980 | 8-bit ink framebuffer, anti-aliased lines/arcs/polys/discs/ellipses, `g_glow`/`g_beam` soft light, the "bed" mask, the stroke font (`g_text`, auto-uppercases). |
| `dsp.h`, `mathx.h` | 220 | Small DSP helpers (SVF, one-pole, softclip, noise) and float math (`tsin`, `exp2fx`, `mtof`, springs, easing). |
| `smp.c/.h`, `smp_data.c` | 5,300 | 8-bit µ-law recordings for BARD and TWANG (generated; don't hand-edit). |
| `plunk_data.c/.h` | 900 | 4-bit ADPCM drum hits for PLUNK (generated). |
| `str.h` | 75 | The plucked-string loop BARD/TWANG feed their recordings into. |
| `inst_*.c` | 300–2,600 each | One instrument each: sound and picture side by side (see below). |

## The instruments

`insts[]` in `synth.c` fixes the order. **Never reorder it**: a recorded note stores its instrument by index.

| # | Name (file) | Knobs K1–K4 | Algorithms | Hidden things (SETUP → EGGS) |
|---:|---|---|---|---|
| 0 | **HERMOSA** (`inst_cozy.c`) — *custom* | BITE, ZOOM, COZY, WAG | WOOF, GROWL, HOWL, YIP, BOOF, SQUEAK, WAVE, MEOW | Christmas party (5+ keys held, or *Jingle Bells* / *We Wish You a Merry Christmas* on WOOF/BOOF), duet howl (hold one note), squirrel (rising run), treat jar (same note repeatedly), tumble (fast playing), cats at the window on MEOW |
| 1 | ORBIT | SWEEP, SPIN, SHIMMER, GRAVITY | NEBULA … HOLE | UFO (hold one note) |
| 2 | KOI | MALLET, RIPPLE, LINGER, SINK | PAN … RAIN | frog (5+ keys) |
| 3 | HAUNT | FOG, DREAD, SHIVER, DEPTH | SEANCE … VOID | eyes (tritone) |
| 4 | TIDE | GLOW, HALO, DRIFT, SURGE | MOON … ABYSS | |
| 5 | **PIPPA** (`inst_pip.c`) — *custom* | TONE, WARMTH, DECAY, TOUCH | FELT, TINES, MUSICBOX, VIBES, LYRE, CLOUD, HUM, FLUTE, MARIMBA (9) — all calm | |
| 6 | BONK | TUNE, DECAY, PUNCH, DIRT | BOOM … JUNK | |
| 7 | URCHIN | RATIO, DEPTH, FUZZ, TAIL | KEYS … CHAOS | |
| 8 | TWANG | DAMP, PICK, TONE, BUZZ | HARP … BOW | |
| 9 | LAVA | FOLD, HEAT, LEAN, SUB | MOLTEN … HOOVER (9) | |
| 10 | KNOT | BLOOM, RING, TWIST, WARP | PURE … VOID | |
| 11 | INK | SLIDE, SHAKE, PRESS, DRY | BRUSH … GLITCH | |
| 12 | BARD | DRONE, COURSE, BITE, AGE | LUTE … ORGAN | |
| 13 | TURBO | CHORUS, TAPE, GLARE, DRIVE | CRUISE … NIGHT | police chase (very fast playing) |
| 14 | TILT | TUNE, DECAY, BOUNCE, BITS | 8BIT … RAVE | TILT (hammered) |
| 15 | PLUNK | TUNE, DECAY, WIND, STORM | WORLD … DICE | |

Anatomy of an instrument file (one `const InstDef` at the bottom):

| Callback | Runs | Does |
|---|---|---|
| `block(const Blk *b)` | audio, once per 32 frames (again per algorithm with LAYERS) | read knobs `b->k[0..3]`, set shared coefficients. Anything that advances must use `b->step`. |
| `note(Voice *v, const Blk *b)` | audio, note-on | reset/seed the voice's own state (`v->s[]`, `v->ph[]`, `v->u[]`). |
| `render(Voice *v, const Blk *b, f32 *out, int n)` | audio, per voice, **maybe on the 2nd core** | write `n` mono samples. Only write `v` and `out`. |
| `post(const Blk *b, f32 *l, f32 *r, int n)` | audio, once on the instrument's stereo mix | optional bus effect (HERMOSA: warmth LP + wag tremolo). |
| `draw(const Vis *vis)` | main loop, every frame | paint the 240×240 picture. `vis` has knobs, voices, level, scope, `notes`/`hand` counters, `fresh`, `enter`. |

## The custom bits in this fork

| Change | Where |
|---|---|
| COZY → **HERMOSA**: dog/cat vocal synth + two dogs in a living room, Christmas tree & party | `core/inst_cozy.c` (whole file), `algo_gain` row 0 in `synth.c` |
| PIP → **PIPPA**: eight calm keyboards + a black Labradoodle; an ordinary instrument (eight algorithms, each with its own knobs) | `core/inst_pip.c` (one `*_render` per algorithm, `pip_render` picks); old lime ink migrated to white in `h1.c` |
| Gift manual | `docs/h1-manual.html` → `.pdf` |
| Tests updated for the renames | `tests/basic.txt`, `tests/knobs.c`, `tests/volume.c`, `tests/eggs.c` |

## "I want to change…" recipes

| Goal | Touch |
|---|---|
| An instrument's name, knob names, algorithm names, colour, default knobs | its `const InstDef` at the bottom of `core/inst_*.c` (then grep `tests/` for the old name) |
| How loud one algorithm is vs. the others | `algo_gain[][]` near the top of `core/synth.c` |
| A sound | that instrument's `render` (and `block`/`note`); try it with `build/h1host OUT inst N algo A wav x key 7 1 run 800 key 7 0 run 1500` |
| A picture / easter egg | that instrument's `draw`; check with `build/h1host OUT inst N run 2500 shot home`; gate eggs with `EGGS_ON` |
| A sound for an easter egg | add to the `CUE_*` enum in `internal.h` and, at the same place in the list, the `CUES[]` table in `synth.c` (`/* ---- cues`) |
| A settings page option | `pages[]` + `page_value()` in `core/ui.c` (and its range in `ParamDef`) |
| Defaults for a fresh unit | `inst_default()` / `h1_state_load()` in `core/h1.c`, the `def` field of each `InstDef` |
| What the white-key LEDs show | `h1_key_leds()` in `core/ui.c` |
| Button holds & combos | `holds()` and the button handler in `core/ui.c` |
| Anything saved | `H1State` in `internal.h` — bumping its size needs a new `H1_VERSION` and a loader path in `h1.c` |

## Limits that bite

- **Flash:** 581,564 B app slot (about 2.4 KB free after the PIPPA rework). Mark drawing code `SMALL`/`APART` if a build says the image is too big; a sound that must be small is `SNUG`, with only `H1_HOT` helpers in its sample loop (see AGENTS.md).
- **RAM:** 475,136 B packed, 8 KB kept spare. Big buffers go in `H1_POOL`.
- **Floats:** `f32` and `1.0f` only; a stray `double` fails the build.
- **Voices:** 8 shared by everything (layers included).
- **Saved-state compatibility:** `insts[]` order, `NALGO`, `PART()` and `H1State` layout are all on-flash formats.

## Tests

`sh tests/run_tests.sh` (host only, no Docker) runs, in order: the device app in fm1-base's simulator
(`basic.txt`, `usbhost.txt`, `looppower.txt`, `export.txt`, `stems.txt`, also single-core), then on the
core alone: `layers.c`, `knobs.c`, `volume.c`, `v022.c`, `ninth.c`, `drone.c`, `looper.c`, `echo.c`,
`cores.c` (1 vs 2 cores bit-identical), `eggs.c`, `v031.c`, `song.c`, `v040.c`, `songmode.c`, `lines.c`.
`sh tests/run_fuzz.sh [SEEDS]` is the crash hunt under ASan/UBSan.
