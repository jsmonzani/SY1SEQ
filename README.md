# 
# SY1SEQ

An extension of SY1. Non official. Use at your own risk.
- 4 tracks free timing sequencer. 4 sequences are saved.
- REC starts at the last bar + metronome for 2 bars (not if PLAY is already active)
- Larger labels
- Fewer patches in bank: 256 instead of 1024 
- vu-meter / CPU meter
- hold SAVE and save or load a pack of all 4 patches (4 slots of 4 patches taken at the end of the library)
- backup of patches and the current midi sequence via tools/sy1_backup.html
- sequences operations: on sequence, keep SEQ pressed and then F, G and A to quantise to 1/8, 1/16 and erase notes (quantization is 50% distance between the original timing and target timing, so you can keep some groove)
- reverb - delays are almost removed (very short buffer)

---

SY1

**Version 1.0.0** · [What's new](https://fenderberg.github.io/fm1-sy1/news/)

SY1 plays one sound, two (**Bitimbral**) or four (**QUAD**) at once. Choose the mode in **GLO → MODE**, alongside
the Split/Stereo audio routing. **GLO → PART** selects a part and sets its limit, Drone mode and octave;
**GLO → MIDI CHANNELS** sets the receive channels. In QUAD, Split sends parts **1+2 left, 3+4 right**; Stereo mixes
all four in stereo. OCT- / OCT+ step through the parts (hold for octave).

QUAD's defaults match the Novation Circuit Tracks: Synth 1/2 on channels 1/2, MIDI 1/2 on 3/4, and every track's
eight macro knobs mapped (synth tracks CC 80–87, MIDI tracks CC 1, 2, 5, 11, 71, 74, 12, 13: see the
[manual's CC table](https://fenderberg.github.io/fm1-sy1/manual/)). Each part has its own arp, Hold/Drone, chorus
and a 0.186 s stereo delay. The Patch Manager supports four parts and channel editing too. Circuit setup:
[docs/QUAD-CIRCUIT.md](docs/QUAD-CIRCUIT.md).

---


A polysynth for the [M-VAVE FM-1](https://github.com/m-vave/fm1_open) that plays **Synth1 patches** (`.sy1`).

**[Website](https://fenderberg.github.io/fm1-sy1/)** · [Try it in the browser](https://fenderberg.github.io/fm1-sy1/emu/) · [Install](https://fenderberg.github.io/fm1-sy1/install/) · [Patch Manager](https://fenderberg.github.io/fm1-sy1/manager/) · [Manual](https://fenderberg.github.io/fm1-sy1/manual/)

**256 community presets are included in the firmware**, ready from first boot: a cross-section of all 13 sound categories, from bass and pads to drums, organ, brass and choirs. From ALL, turn
**ALGORITHM left once to FACTORY**, then browse **F001–F256** with PRESETS. They use program flash,
leaving all **1,024 user slots** available; existing patches and program numbers stay unchanged.
The eight original sounds P01–P08 remain available too.

**Two sounds at once:** press OCT- and OCT+ together for **bitimbral mode**: two parts, L and R, each with its own
patch, arpeggiator, Hold/Drone and effects, the second on the FM-1's second core. Layer them (DOUBLE), send them
to the two outputs (SPLIT), or play them from two MIDI channels (3 and 4 to begin with) of any DAW, groovebox or
sequencer. **Four sounds at once:** QUAD plays parts 1–4 on channels 1–4, the Circuit Tracks' two synth and two
MIDI tracks, with every track's macro knobs mapped.

Two oscillators and a sub, FM / ring / sync, four filter types, three envelopes, two LFOs, arpeggiator,
unison, ten effects, EQ, tempo delay and chorus: Synth1's 99 parameters, under Synth1's own numbers, so its
patches load as they are. Every parameter can also be edited on the FM-1 itself.

The [Synth Editor](https://fenderberg.github.io/fm1-sy1/editor/) lets you play and edit all 99 patch parameters in the browser. Open a community preset, a local `.sy1` file or a ZIP bank. Hold a note while you turn the knobs, then save a new `.sy1` file. You can also open a selected library patch in the editor from the Patch Manager.

**Find a sound first:** the [Patch Manager](https://fenderberg.github.io/fm1-sy1/manager/) includes **3,174 presets in 27 community banks**. Search names, filter banks and sound categories, save favourites and preview in the page. Then arrange your FM-1's 1,024 slots like a set list: drag sounds in, reorder, rename, sort, tidy up, and sync the result over USB in one go. It also imports your own `.sy1` files, folders, bank ZIPs and ZIP collections containing bank ZIPs, entirely locally.

<img src="docs/img/screen-play.png" width="240" alt="NORD: red strip, ivory text, Warm Pad"> <img src="docs/img/screen-green-play.png" width="240" alt="GREEN LED: green letters and segment numerals on black"> <img src="docs/img/screen-lcd-play.png" width="240" alt="GREEN LCD: dark letters and graphs on green">

SY1 is built on [fm1-base](https://github.com/charlesvestal/fm1-base). Its parameter laws (envelope times,
filter curves, FM index and the rest) are the measurements of the original Synth1 published by
[oxo_synth2](https://github.com/chab/oxo_synth2) (MIT). See [THIRD_PARTY.md](THIRD_PARTY.md).

SY1 is not affiliated with or endorsed by Daichi Laboratory. Its engine contains no Synth1 code. The separate community preset library retains original banks, readmes and author terms; see [preset credits](app/site/library/CREDITS.md).

Latest release: [v1.0.0](https://github.com/fenderberg/fm1-sy1/releases/tag/v1.0.0) · [What changed](CHANGELOG.md) · [What's new on the website](https://fenderberg.github.io/fm1-sy1/news/)

The Firmware Hub card is defined in [fmhub.json](fmhub.json). SY1 1.0.0 uses the USB identity **FM-1_51010000** (project prefix 51). See [hub submission and hardware test status](docs/FIRMWARE-HUB.md). SY1 does not read other firmwares’ projects or samples; switching firmwares can overwrite their storage.

## Status: early

| Part | State |
| --- | --- |
| Engine (`app/dsp/`) | Works; tested on the host: `make test` |
| `.sy1` reader, old versions too (ver < 109) | Works; tested in C and in JavaScript against each other |
| App: screen, panel, keys, MIDI, patch storage | Passes in fm1-base's simulator (`app/tests/basic.txt`) and in `make test-app` |
| Browser emulator with a patch loader | Works: drop `.sy1` files or a `.zip` bank on the page |
| Firmware (`./build.sh`) | Builds; installs and runs on one FM-1 (driven over USB with `base/tools/fm1_remote.py`) |
| Voices on the FM-1 | About 7 on one core: a plain voice costs about 10 % of the render's time, a detuned one with chorus about 12 %. Bitimbral renders its second part on the second core: measured, two parts of 8 voices cost what one does |
| Sound on the FM-1, and compared with the original Synth1 | **Not judged yet** |
| Patch library and hardware manager | 3,174 hosted patches; local nested-ZIP import; search, favourites, in-page preview; staged slot editing (add, move, rename, sort, sets) with acknowledged USB sync |

## Try it in the browser

```sh
git clone --recursive https://github.com/fenderberg/fm1-sy1 && cd fm1-sy1
./build.sh --web                                  # needs Emscripten (emcc) and Python with Pillow
python3 -m http.server 8471 --bind 127.0.0.1 --directory app/build/emu
```

Open <http://localhost:8471>, switch the FM-1 on, and drop your Synth1 patches on the page. Turn PRESETS
past P08 to play imported user slots, or choose FACTORY with ALGORITHM to browse the 256 included sounds. The page loads the emulated FM-1 only; for a real one, see
below.

## Build and test

```sh
make test          # the engine: maths, tuning, envelopes, the patch reader, 400 random patches
make test-app      # the app against a stand-in for the FM-1
make test-web      # reader against C, nested ZIPs, library integrity and placement (Node >= 22.16)
make test-site     # website navigation, local links and scripts (needs existing release and browser builds)
make preview-nord  # the full Nord UX: simulator checks and screenshots of all 35 subpages in all three display styles
make all           # build/s1render (a patch to a WAV file) and build/sy1pack (patches to a SysEx file)

./build.sh --host  # fm1-base's simulator, then:
app/build/host/sy1_host app/tests/basic.txt app/build/host
./build.sh         # the firmware: app/build/sy1.fwsc (JieLi toolchain and AC79 SDK: see base/README.md)
```

Build the complete website with `make site VERSION=1.0.0` after building the matching release package and
browser emulator, with Emscripten (`emcc`) on your PATH for the editor audio engine. It includes the Patch Manager and shared navigation on every page. Preview it with
`python3 -m http.server 8471 --bind 127.0.0.1 --directory app/build/site`.
The app-owned builder is `tools/make_site.py`; the shared theme and homepage are in `app/site/`.
`tools/publish_site.sh VERSION [--push]` builds the firmware, emulator and complete site, and optionally publishes it
with a normal update to `gh-pages` (no history rewrite).

Optional browser integration QA, with Playwright already installed and the complete site served locally:

```sh
PLAYWRIGHT_MODULE=/path/to/playwright/index.mjs node host/editor_browser_test.mjs
PLAYWRIGHT_MODULE=/path/to/playwright/index.mjs SY1_TEST_COLLECTION=/path/to/zipbank.zip node host/manager_browser_test.mjs
```

With `playwright-core` instead, add `SY1_TEST_CHANNEL=chrome` (or `msedge`) to drive an installed browser.

It uses a simulated MIDI device and never writes to physical hardware. `SY1_TEST_URL` defaults to
`http://127.0.0.1:8473`; omit `SY1_TEST_COLLECTION` to skip the external full-collection import check.

`build/s1render PATCH.sy1 out.wav -n 48,60,64,67 -hold 2 -tail 2` renders a patch with the engine exactly as
the FM-1 runs it.

## Patches on the FM-1

The [Patch Manager](https://fenderberg.github.io/fm1-sy1/manager/) works without hardware for browsing,
local import and in-page previews. Connect an FM-1 running SY1 in Chrome or Edge (allow MIDI with SysEx) and
it reads all 1,024 user slots. Add sounds from the library, drag slots to reorder them, rename them, set
their character, sort or close gaps, and save whole layouts as sets. Every edit is staged in the browser and
can be undone; **Sync** then writes only the slots that changed, each acknowledged by the FM-1. Reading whole
slots back uses SysEx command `07` (`app/bank.h`); an FM-1 on 0.3.1 or earlier reports names only, so the
manager limits itself to adding and removing there.
The FM-1 holds 1,024 user patches at a time, in addition to 256 community factory presets and eight original built-in patches.

The supplied `zipbank.zip` matches the file in the [Internet Archive Synth1 collection](https://archive.org/details/synth1_202202),
whose metadata credits the compilation to **techno-addicts**. Our inventory found 175 banks / 16,698 patch
entries (16,376 byte-unique), independently of the archive title’s count.
Import the full collection locally and browse it a bank at a time. Only the 27 banks with explicit
redistribution grants in their original notes are publicly hosted here; others stay local. Imports last
for the current tab; favourite IDs are saved in this browser. No imported files are uploaded.
Original Synth1 presets may sound different in this lighter engine; see the manual's limitations.

The [factory selection](https://fenderberg.github.io/fm1-sy1/library/factory500.zip) is also downloadable
with complete original bank notes and [credits](app/presets/CREDITS.txt). The manager's **Factory** filter
shows the included sounds for preview; there is no need to transfer them again on version 0.3.0 or later.
The selection (new in 0.5.0: 211 of the 256 were not in the 0.4 bank) contains 256 distinct parameter sets from all
27 public banks, a cross-section of the Patch Manager's 13 categories: 22 each of Bass, Pad, Lead, Keys, Plucks, Arp,
Drums & Percussion and Strings, 21 each of Brass & Woodwinds, Organ and FX, 9 Vocal & Choir and 8 Other.
`tools/factory_pick.mjs` takes the category from the name by the manager's own rules and admits a patch only when its
sound agrees (a pad's slow or long envelope, a pluck's short decay, a drum's dying hit, an organ's held note, an
arpeggio's arpeggiator), leaving out init and test patches and closed or silent sounds; at most two of one name
series are taken, so a category short of variety gives its places to the others. Every one renders audible, finite audio in the host test. This is automated curation, not a listening test.

SAVE on an F preset creates a user copy and keeps its factory original. Erasing user patches leaves the
factory bank available. Full readmes are also embedded in the firmware and can be read over SysEx command
0x06; see [the protocol](app/bank.h). Regenerate from the committed website banks with
`node tools/make_factory500.mjs`, then run `make test-app test-web` to verify every record and original file.

For the command-line sender, with the FM-1 running SY1 connected over USB:

```sh
make all                                     # once: builds build/sy1pack
tools/sy1_send.py folder/ bank.zip one.sy1   # .sy1 files, folders of them, .zip banks
tools/sy1_send.py --count                    # how many slots are in use
tools/sy1_send.py --erase                    # erase every loaded patch (the built-in ones stay)
```

The patches follow the ones already there (`--first N` chooses the slot). Each is acknowledged by the FM-1
before the next is sent. It needs Python with `mido` and `python-rtmidi`. The FM-1 holds 1024 patches; turn
PRESETS past `P08` to reach them.

`build/sy1pack bank.syx folder/*.sy1` writes the same frames to a SysEx file instead, for any SysEx tool
(leave 200 ms or more between messages: each is a write to the flash). The protocol is at the top of
[app/bank.h](app/bank.h).

## Controls

| Control | What it does |
| --- | --- |
| PRESETS / ALGORITHM | Patch within category / category. Empty categories are skipped; both lists wrap |
| HOME, EDIT, SEL, ENV, LFO, FX, GLO | Open Play, Osc, Filter, Env, LFO, Effects or Global. Press again for the next row. On HOME → PATCH, KNOB1 (VARIATION) auditions eight variations of the current sound. Turn back to BASE to restore it. |
| ARP | Tap: arp on/off. Hold 0.5 s: Arp settings; hold again: next row |
| SEQ | Arp on: chord HOLD. Arp off: DRONE. Tap again to release |
| SELECT | Choose a row |
| KNOB1–4 | The chosen row's four values |
| SAVE | Save the patch (a built-in one goes to the first free slot) |
| REC | Undo the edits and release hold/drone |
| PLAY | All notes off |
| OCT− / OCT+ | Octave |

MIDI in over USB and TRS: notes, pitch bend, the wheel and other controllers (as the patch routes them),
sustain pedal, aftertouch, program change (the patch) and MIDI clock (the tempo of the arpeggiator, the delay
and tempo-synced LFOs).

The firmware, host simulator and browser emulator share the Nord-style screen: a fixed patch header, red
subpage strip, sound diagram, four encoder columns and a permanent playing-status footer. Amber shows the
active control; grey notches show saved values. Pages remember their last subpage during the session.
Envelope, LFO and arp feedback uses a compact engine snapshot. See the
[complete screen gallery](docs/mockups/nord-redesign/index.html) and [manual](app/docs/MANUAL.md).

All three display styles remain available in **1.0.0**: **NORD**, **GREEN LED** and **GREEN LCD**. Choose **GLO → SYSTEM (4/5) → KNOB2**.
GREEN LED uses green pixel lettering and segment numerals on black. GREEN LCD uses dark lettering
and graphics on a soft green background, with a lighter focus panel. Both retain the graphs and live
feedback. KNOB1 chooses NORD, GREEN (LED), or LCD.
NORD remains the default. This is a global preference, saved while idle; old settings migrate without
losing the selected patch or other controls. Build with `./build.sh --release 1.0.0` and
`./build.sh --web --release 1.0.0`, or on GitHub with the *Release build* workflow
(`gh workflow run release.yml -f version=1.0.0`), which builds the package, the emulator and the website. Optional browser QA is `node host/display_browser_test.mjs`
with `PLAYWRIGHT_MODULE` as above and `SY1_TEST_URL` pointing to the complete site.

See [all 32 pages in three styles](https://fenderberg.github.io/fm1-sy1/manual/screens/).

HOLD replaces the latched chord when you play again after releasing every key. Drone has STACK (add notes;
play one again to remove it) and REPLACE (new gesture replaces the chord), selected on Arp row 2 or Voice row 4.
Both work with the panel and MIDI. PLAY and MIDI Stop clear all held notes. A patch change also clears hold.

Categories: ALL, then the 13 sound categories of the Patch Manager (BASS, PAD, LEAD, KEYS, PLUCK, ARP, DRUMS, STRINGS, BRASS, ORGAN, VOCAL, FX and OTHER), USER (every stored patch) and FACTORY (the 256 bundled community presets).
Imported names suggest a category; Voice row 4 lets you correct it and SAVE keeps it with the patch.
The header shows the browser category; ARP/SEQ lights and the footer show ARP, HLD or DRN.

See [performance ideas](docs/PERFORMANCE.md) for the next improvements, without adding a sequencer.

## How it differs from Synth1

The engine is a lighter reimplementation of the same structure, not a bit-exact copy. Simplified for the
FM-1 on purpose:

- Oscillators use polyBLEP instead of band-limited tables per note (no memory for the tables).
- Envelopes, LFOs, pitch and cutoff move at 1/16 of the sample rate, interpolated.
- The LPDL filter (type 4) plays as the 24 dB ladder; effect a.d.1 uses a.d.2's curve.
- Delay: 0.74 s a side at most (memory); longer times play an octave shorter. 16-bit storage.
- Delay and chorus together: the echoes also reach the output directly, not only through the chorus.
- Detune: osc1 gets its eight copies, the sub does not.
- Pitch bend and LFO pitch are not quantised to 1/128-octave steps.
- 8 voices by default (GLO → PART → PART LIMIT, 1–16); on an overload one is dropped.

## Layout

```
app/dsp/              the engine: s1_synth (voices), s1_fx (effects), s1_patch (.sy1), s1_tables (generated)
app/app.c, bank.h     the FM-1 app; patch storage and the built-in patches
app/web/emu/app.js    the emulator page's patch loader
host/                 WAV renderer, patch packer, tests
tools/gen_tables.py   makes s1_tables.* and the loader's tables from oxo_synth2's measured tables
tools/sy1_send.py     sends patches to an FM-1 over USB MIDI
tools/publish_site.sh builds the site (app/site, app/docs) and pushes it to gh-pages
app/site/             the site's front page and the Patch Manager
base/                 fm1-base (git submodule)
```

## Licence

MIT: see [LICENSE](LICENSE). Third-party material keeps its own licence: [THIRD_PARTY.md](THIRD_PARTY.md).
