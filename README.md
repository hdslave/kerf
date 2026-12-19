# hdslave Kerf 0.6.8

**Downloads** · [SP-16 0.6.8](https://github.com/hdslave/kerf/releases/download/v0.6.8/hdslave-Kerf-0.6.8-SP16.zip)

**Current release 0.6.8**. Umber Saw and Flare Saw Alt add two saw bass voicings.

A monophonic subtractive synthesizer for the Pioneer DJ TORAIZ SP-16, built to [sp16plugins](https://github.com/hdslave/sp16plugins) SPEC 0.2. The CLAP id is `com.hdslave.kerf` and the file is `Kerf.clap`. Both are permanent once a project has saved them. Kerf is a working name.

It is an original instrument. It is not a model of any commercial synthesizer.

![Kerf on the SP-16 plug-in canvas with a held note, saw and square oscillators and the low-pass filter selected](docs/kerf-panel.png)

## What the core can actually do

The SP-16's i.MX 6Quad runs four Cortex-A9 cores at 996 MHz. Each core has a 32 KiB instruction cache and a 32 KiB data cache, with 32-byte lines. The NEON unit is 64 bits wide, so a 128-bit operation issues as two beats, and there is no fused multiply-add: VFPv4 is not legal on this unit. A 64-frame callback at 44.1 kHz lasts 1.45 ms, and the plug-in shares that audio thread with the host.

The choices below are the ones that spend those limits on a subtractive voice instead of on overhead.

- **Oscillators advance in four-sample groups.** Unsigned 32-bit phase counters wrap at one cycle. On the square bass path, one vector holds the three oscillator phases. If there are no edges in the group, the square mix needs just one calculation. Other waveforms use NEON across time. When a pulse width moves, each sample tests its own edge position. Muting oscillator 2 skips waveform work while its phase keeps running.
- **The voice fits in 128 bytes.** The four 32-byte lines hold phases and steps, filter coefficients and targets, filter state with boost, envelope and centered gain, and the remaining control and noise state. On ARM, the mixer can advance four samples of automation together. The noise generator carries state across tuning periods. The recursive filter still runs in sample order. The voice writes directly to the left output. Only a silent tail needs clearing. One gain and ceiling pass writes the same signal to both channels.
- **The sample loop is multiply-then-add.** The file is compiled with `-ffp-contract=off`. A block that shares one control frame matches a block that repeats that frame on every sample, bit for bit.
- **No wavetable.** A table big enough to be band-limited blows the data cache; that showed up as extra L1 misses on this core when it was tried in other plug-ins. Kerf's oscillators are PolyBLEP saws and DC-centered squares, and a PolyBLAMP triangle made from the phase. The 32-bit phase steps are computed with the pitch every 16 samples via `vcvtq_n_u32_f32`, and PolyBLEP/PolyBLAMP divides by the step only inside the cold edge path, so neither the inner loop nor the control tick pays for per-oscillator reciprocals.
- **Pitch, the filter and the LFO stay out of the inner loop.** Every 16 frames of that voice's own life, not of the host's block, the voice retunes. `glibc`'s `exp2f` and `tanf` on the unit's library are thousands of instructions, so Kerf reuses detune and drive opening while the controls are steady and per-retune curves (oscillator 1 pitch and cutoff modulation) run in a single-beat 2-lane NEON `audioExp2_2` whose constants fit in one 32-byte L1D line, plus a reflected Taylor `tan`. Sixteen frames is short enough that a host splitting the block anywhere from 1 to 64 frames hears the same signal. A fresh set of coefficients always takes a real tuning tick. When the pitch, filter and modulation inputs are stationary, a voice can then reuse those targets across callbacks. The LFO keeps running while its depth is zero. Changing the voicing, pitch bend or filter invalidates the relevant cached values.
- **Linked or independent filter movement.** By default the filter follows the amplitude envelope, scaled by Filter env, plus key tracking, an LFO, note pressure and optional velocity modulation. The optional filter decay runs on the same 16-frame clock as pitch. The amplitude envelope is one multiply-add per sample toward its target, and it snaps to silence under −120 dB, which is what lets the plug-in sleep.
- **Control updates follow the voice clock.** Held notes reuse prepared control values. Patch edits, note changes, expression and LFO timing invalidate them. Pitch and filter ramps advance with the sample clock, and Kerf converts cutoff to Hz on voice ticks. Changes to oscillator mix, drive and pulse width still reach the filter input every sample. A centered voice needs one output level and ceiling calculation for both channels. NEON checks 16 samples together at a steady level and four at a time during a ramp.
- **The plug-in does not touch the floating-point control register.** NEON flushes subnormals on its own. DriftOS already sets flush-to-zero and default NaN on the audio thread. The scalar and NEON kernels were compared with those bits set.

A new note takes priority. Releasing it brings back the last key still held. A choke fades in about a millisecond. If a new attack cuts short a release or choke, Kerf sends NOTE_END for the old note at the incoming attack. A choke for an unrelated key leaves the tail alone.

Pitch bend and channel pressure follow the note’s MIDI channel. Each held note remembers its own tuning and pressure, including changes you make while a newer note is playing.

## The instrument

Two oscillators (saw, square, triangle), a tunable square sub that starts one octave down, and noise. The saw, square and triangle are scaled so they arrive at the filter at about the same loudness; a raw square is nearly twice as loud as a saw and used to jump the level every time the wave changed. A square is band-limited on the rising edge and at the pulse width, and the pulse is centered, so a narrow or wide width does not lean the level into the clipper. The triangle's corners are rounded only on the samples that land on a corner. The mix goes through a soft clip that stays linear on a quiet note and rounds a loud one, then a state-variable filter: low pass, band pass, high pass or notch. Drive also opens the filter by up to about eleven semitones, so the harmonics it adds are not all stranded above the cutoff.

**Drive curve** has two settings. Classic is the original response and the default for existing projects. Smooth uses a gentler cubic with a 0.18 coefficient and clamps the input at ±1.36, before the curve turns back. Its output gain is the Level gain divided by one plus normalized Drive. This reduces level jumps but loudness still depends on the patch. The curve and gain move over 10 ms. Switching curves keeps the same filter opening.

**Input trim** lowers all four sources together by up to 12 dB before Drive. Trim uses the existing 10 ms mix ramps and leaves the filter opening and stored mix settings alone. Lower it for less saturation, then use Level to match loudness. Start at −6 dB on driven saws or squares. A triangle can sound different with less drive, so compare both settings.

**Velocity to cutoff** darkens softer hits by up to four octaves. At a depth of three octaves, half velocity lowers cutoff by 1.5 octaves. Full velocity leaves cutoff unchanged. The calculation runs when the active note or the depth changes. Pressure and the filter envelope still work independently.

The envelope is a one-pole curve. Attack, decay and release each arrive in about the time the knob names, and the decay and release keep a tail instead of falling in a straight line. The same curve opens the filter when Filter decay is set to Linked. Resonance is squared across the knob, so the middle of the dial is already a peak and the top stays short of oscillating on its own. As resonance goes up, a little level comes out of the body of the sound, the way a resonant low pass does, which keeps a bright patch from taking over the mix.

Filter coefficients ease across the 16-sample tuning period, so a sweep is not a staircase. The first sample of a note jumps straight to its cutoff.

One LFO, free or locked to the beat, the eighth or the sixteenth, moves pitch and the filter. Glide is from the pitch the voice is already at. Oscillator 2 starts 37% of a cycle ahead by default. The output is centered. After Level, the sum is linear up to half scale and then eases toward a ceiling.

Channel pitch bend and channel pressure arrive as CLAP note expressions. Tuning is in semitones. Pressure opens the filter by up to two octaves. Neither is required.

Level is the headroom. At the default of −12 dB, the checker's one-second figure peaks at 0.143, about −17 dBFS, under the half-scale knee. A sustained saw, square and triangle at the same mix sit within about 1 dB of each other. Velocity scales the amplitude linearly.

### Articulation

**Pitch start** shifts both oscillators and the sub at the beginning of a note. Set it above zero for a downward sweep or below zero for a scoop. The range is ±36 semitones. **Pitch decay** sets how long it takes the initial offset to shrink to 1% of its starting value, from 1 ms to 5 s. The offset advances on the existing 16-frame tuning clock. It has its own decay, independent of the filter envelope, glide and pitch bend. A zero starting offset disables the sweep.

**Osc 2 phase** sets the starting point of the second oscillator, from 0% to 100% of a cycle. Both ends align it with oscillator 1. Try 25% with equal pitches for a different harmonic balance. These three controls latch at the next attack, so a step lock on a held note cannot jump phase or restart a sweep.

**Trigger** controls how a new key joins a held note. A fresh phrase always starts an attack. Returning to an earlier held key keeps the envelopes moving.

| Trigger | Glide off | Glide on |
| --- | --- | --- |
| Auto | New attack | Connected notes with a slide |
| Legato | Connected notes with an immediate pitch change | Connected notes with a slide |
| Retrigger | New attack | New attack with a slide from the previous base pitch |

A new attack restarts the oscillators, amplitude, pitch and filter envelopes, filter state and LFO. Legato carries them forward.

### Contour

**Filter decay** starts at Linked. Turn it up to let the filter move independently of amplitude. The time from 1 ms to 5 s describes the fall to 1% of the initial modulation. A positive **Filter env** gives a bright attack over a sustained note. A negative amount starts dark and opens toward the cutoff setting. A zero amount leaves the cutoff alone.

**LFO phase** sets the starting point of the triangle wave. Try 50% with a beat-synced filter to move the bright part of each pulse by half a cycle. Both 0% and 100% start at the same point. Filter decay and LFO phase latch on a fresh attack. Connected notes keep the current sweep running.

**Note blend** smooths a change of key while the voice is sounding, including a return to a held key or a new attack during release. Choose Off, 8, 16 or 32 samples. At 44.1 kHz the longest setting lasts 0.73 ms. It interpolates from the last output sample to the incoming note and adds no delay or second voice. It leaves the first attack from silence alone. A change of length applies to the next transition.

### Harmony

Kerf can play a three-note chord from one key. Set **Osc 2 interval** and **Sub interval** in semitones relative to oscillator 1. Both span −24 to +24. **Detune** adds its usual continuous offset to oscillator 2. Raise **Osc 2 mix** and **Sub** so both notes are audible.

| Sound | Osc 2 interval | Sub interval |
| --- | ---: | ---: |
| Original voicing | 0 | −12 |
| Major triad | +4 | +7 |
| Minor triad | +3 | +7 |
| Open fifth with deep bass | +7 | −24 |

**Tuning** defaults to Equal, which uses twelve equal steps per octave. Pure uses fixed ratios to the played note. With Detune at zero, a major third is 5/4, a minor third is 6/5 and a fifth is 3/2. For a 220 Hz root, the major triad is 220, 275 and 330 Hz. The root still follows the host's pitch bend and glide. High notes remain subject to the oscillator frequency ceiling.

The two intervals and tuning latch on the next fresh attack. For a chord change on every sequencer step use Retrigger. Legato carries the voicing through connected notes. All three oscillators share one amplitude envelope, drive and filter. Kerf still plays one voice with last-note priority.

### Encoders

| Page | 1 | 2 | 3 | 4 | 5 | 6 |
| --- | --- | --- | --- | --- | --- | --- |
| Sound | Osc 1 | Osc 2 | Detune | Cutoff | Resonance | Level |
| Mix | Osc 1 mix | Osc 2 mix | Sub | Noise | Drive | Filter |
| Envelope | Attack | Decay | Sustain | Release | Filter env | Key track |
| Motion | Glide | LFO rate | LFO pitch | LFO filter | Pulse width | LFO sync |
| Drive | Drive curve | Drive | Cutoff | Resonance | Sub | Level |
| Dynamics | Input trim | Velocity to cutoff | Cutoff | Filter env | Drive | Level |
| Articulation | Pitch start | Pitch decay | Osc 2 phase | Trigger | Glide | Attack |
| Contour | Filter decay | Filter env | Cutoff | Resonance | LFO phase | Note blend |
| Harmony | Osc 2 interval | Detune | Osc 2 mix | Sub interval | Sub | Tuning |

### Playing from the panel

**Play** keeps the two oscillators, filter and amp envelope within reach on the 780 × 285 screen. The orange mark shows which oscillator the big knob controls. The voice light follows the note through its release.

| Control | Gesture |
| --- | --- |
| OSC 1 / OSC 2 | Tap to cycle through saw, square and triangle. Drag the tile to set its mix. Push the big knob to switch oscillators without changing the sound. Turn it to step through waveforms. |
| Filter | Tap LP, BP, HP or NT for low-pass, band-pass, high-pass or notch. Drag across the graph for cutoff and up for resonance. Drag CUT or RES below the graph to change just that axis. |
| Amp envelope | Drag a point or its A, D, S or R field. The stage stays under your control until you lift your finger. |
| F ENV / LFO | Drag to set filter envelope depth or LFO pitch depth. |
| Level | Drag to change output gain. The strip shows the gain setting. |

The graphs illustrate the settings. The filter cursor shows base cutoff and resonance before modulation. Smaller host canvases prioritize the filter pad and oscillator tiles.

### Editing by touch

![Kerf Edit view with the six Sound controls](docs/kerf-editor.png)

Tap **Edit** to reach all 37 parameters. Each bank uses the six controls in the encoder table above. Kerf asks the host to select that bank for K1–K6 when you tap it or return to the track. If you changed the encoder page separately, tap the bank again to bring it back. Older DriftOS builds may require switching to **Play** and back to **Edit**. Turn the big knob to browse one bank per detent. Press it or tap **Play** to return to the performance view and the Sound bank.

- Drag right or up to increase a value. The first four pixels of motion determine the direction. The control stays selected if your finger crosses another field.
- For **fine adjustment**, start a continuous drag, then move 36 pixels away from that line. While FINE is visible, the same travel makes one eighth of the change. Return to the original line for normal speed.
- Tap an enumerated setting to cycle through its choices, or drag to step through them. Interval controls move in semitones.
- Picking a bank leaves the sound untouched. Edits to the sound mark the plug-in state for the host to save.

The UI thread paints only changed regions. The [Kerf logo](docs/kerf-logo.svg) and [optical disc artwork](docs/kerf-artwork.png) are built into the module. Below 780 pixels, the full panel uses a smaller disc and keeps the lettering at its original size. Neither layout needs runtime scaling or animation.

### Presets

The four original presets keep their keys and settings. Saw Pad (`saw-pad`) follows the beat. Square Bass (`square-bass`), Keys (`keys`) and Fifth (`fifth`) also use Classic.

- **Square Punch** (`square-punch`) uses Square Bass with 1.75× Drive, 207 Hz Cutoff and −10.6 dB Level. The test phrase has the same average level to within 0.01 dB, with 2.17 dB more peak headroom required.
- **Smooth Lead** (`smooth-lead`) pairs two slightly detuned saws at 85% Drive with the Smooth curve.
- **Glass Keys** (`glass-keys`) adds a quiet saw one octave above a triangle. It uses Smooth, −4.25 dB trim and 3.5 octaves of velocity depth.
- **Touch Bass** (`touch-bass`) mixes a square, a saw and a sub with Smooth, −4 dB trim and three octaves of velocity depth.
- **Drop Kick** (`drop-kick`) starts 30 semitones up and falls into a triangle in about 70 ms. Try MIDI note 36.
- **Scoop Lead** (`scoop-lead`) rises a fifth into tune over about 165 ms. Legato saves the scoop for the first note of each phrase.
- **Phase Pluck** (`phase-pluck`) starts two squares a quarter cycle apart with a short four-semitone pitch fall.
- **Rubber Bass** (`rubber-bass`) uses a 181 ms filter decay and a 32-sample blend over a sustained bass note.
- **Bloom Keys** (`bloom-keys`) opens the filter over 976 ms and starts the LFO a quarter cycle ahead.
- **Offbeat** (`offbeat`) offsets its beat-synced LFO by half a cycle.
- **Velvet Major** (`velvet-major`) stacks a pure major third and fifth above the root with a sustained envelope.
- **Minor Stab** (`minor-stab`) pairs a square and saw with a short filter sweep and a fifth from the sub.
- **Deep Fifth** (`deep-fifth`) combines a pure fifth with a square two octaves below the root. Try MIDI note 57.
- **Umber Saw** (`umber-saw`) layers two saws over a square sub. Hold MIDI note 36 to hear the resonant sweep settle into the low mids.
- **Flare Saw Alt** (`flare-saw`) is a separate, brighter alternative to Rubber Bass. It opens the filter wider on each attack. Noise adds a bright edge above the two saws and sub.

State version 1 keeps the CLAP id, filename, existing preset keys, first 34 parameter ids and first eight encoder pages. Osc 2 interval, Sub interval and Tuning use ids 35–37. When absent they load as 0, −12 and Equal. The Detune setting of each saved patch stays intact.

## Cost

The counts cover complete CLAP process calls with events, using GCC 11.4 and `qemu-arm -cpu cortex-a9` at 44.1 kHz. Each block contains 64 frames except for a short final block where needed. Hardware timing and listening still need a physical SP-16 check.

**0.6.6 compared with 0.6.5.** All 848 reference renders matched bit for bit. Each of the 166,332 measured calls across 182 workloads used fewer guest instructions than in both 0.6.5 and 0.6.4. This includes all 14,259 calls that had become more expensive in 0.6.5. The total fell from 788,083,821 to 737,361,279 (6.44%). The busiest call, with overlapping notes and multiple control changes, fell from 16,361 to 15,769. The classic phrase peak fell from 8,277 to 8,021.

Kerf now builds four oscillator phases together and tests for a flat part of the pulse before doing any edge correction. With static tuning and the amplitude exactly at sustain, the general oscillator path can process several tuning periods together. The LFO still advances once per 16 frames in the original order. A callback without pending edits goes straight to audio processing.

The modeled L1 counts below were identical on both guest stack layouts. The model warms calls 48–127 and measures call 128. Each arrow goes from 0.6.5 to 0.6.6.

| Workload | Instructions | Distinct data lines | L1 data misses | L1 instruction misses |
| --- | ---: | ---: | ---: | ---: |
| Held square bass | 2,108 → 2,071 | 69 → 69 | 0 → 0 | 0 → 0 |
| Cutoff moved 7 samples earlier | 5,918 → 5,855 | 96 → 96 | 5 → 5 | 39 → 39 |
| Cutoff moved 32 or 160 samples earlier | 5,918 → 5,855 | 96 → 96 | 0 → 0 | 0 → 0 |
| Band-pass | 4,884 → 4,133 | 72 → 71 | 0 → 0 | 0 → 0 |
| Saw lead | 4,974 → 4,576 | 76 → 74 | 0 → 0 | 0 → 0 |
| Triangle | 5,300 → 4,975 | 78 → 76 | 0 → 0 | 0 → 0 |

**0.6.5 compared with 0.6.4.** The 848 reference renders matched bit for bit. Across 182 timed workloads and 166,332 calls, total guest instructions fell 0.41%, from 791,351,406 to 788,083,821. The highest count fell from 16,432 to 16,361. Some calls cost more, including the classic phrase peak of 8,277 versus 8,259. Separate tests exercise channel and held-note expression, host event limits and sustain automation. All 216 comparisons of randomized note and automation sequences matched across block sizes in 0.6.5.

| Workload | Retune branch `b9f28d0` | 0.2.0 | 0.3.0 | 0.4.0 | 0.5.0 | 0.6.0 | 0.6.1 | Reduction from 0.6.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Classic phrases, mean over 7,584 calls | 5,872 | 4,529 | 4,068 | 3,968.49 | 3,873.50 | 3,798.73 | 3,746.65 | 1.4% |
| Classic phrases, peak | 14,170 | 9,719 | 8,648 | 8,560 | 8,452 | 8,350 | 8,259 | 1.1% |
| Cutoff change, peak | 363,576 | 7,503 | 7,027 | 6,933 | 6,629 | 6,488 | 6,353 | 2.1% |
| Level change, peak | 54,006 | 5,537 | 5,219 | 5,124 | 5,055 | 4,966 | 4,927 | 0.8% |
| Detune change, peak | 48,945 | 7,191 | 6,711 | 6,625 | 6,349 | 6,208 | 6,073 | 2.2% |
| Resonance change, peak | 49,859 | 12,908 | 12,140 | 11,958 | 11,674 | 11,647 | 11,476 | 1.5% |
| Mix change, peak | 48,981 | 22,988 | 13,394 | 12,276 | 12,121 | 12,081 | 11,341 | 6.1% |
| Drive change, peak | 49,017 | 23,072 | 13,458 | 12,340 | 12,185 | 12,145 | 11,405 | 6.1% |
| Pulse width change, peak | 49,078 | 23,208 | 13,502 | 12,409 | 12,254 | 12,210 | 11,470 | 6.1% |

The control tests start a square bass note and change one control at frame 8,192. Peaks include note onset. The four phrases with Smooth averaged 3,746 instructions and peaked at 8,244. In 53 tests with automation, retriggers and repeated locks, the mean fell from 5,470 to 5,215 and the peak from 17,264 to 16,441.

In 0.6.1 a sustained square voice can process several stationary tuning periods together. It still advances the LFO in 16-frame steps and retains the exact countdown at the next event. The other waveforms share the edge correction code across filter modes. During a source ramp, the filter state, boost and envelope stay local until the group finishes. Gain changes no longer rebuild voice coefficients. The compiler checks the parameter table order so the event handler can resolve step locks with a bounds check.

Against 0.6.0, all 848 renders matched bit for bit. Every one of 166,332 measured callbacks used fewer guest instructions. Both mean and peak fell in all 182 timed workloads. The total fell from 804,358,249 to 791,354,649 instructions (1.62%). The 15 Harmony phrases averaged 4,798 instructions, down from 4,890, with a peak of 8,321. All 17 factory states and the panel draws and dirty rectangles matched. These tests do not establish timing on hardware.

Changing the voicing can change the cost. With the same notes and controls apart from the two intervals and tuning, the three new patches averaged 0.7% to 1.4% more instructions than their unison and octave-down versions in 0.6.0. The oscillator edge corrections depend on pitch. With a 220 Hz root and no detune, the measured major third was 277.183 Hz in Equal and 275.000 Hz in Pure. Both oscillator 2 and the sub were within 0.001 cent of their target ratios at +3, +4, +7 and −24 semitones in both modes.

On six overlapping note sequences in 0.5.0, a 32-sample blend reduced the RMS jump at the 162 key changes by 50.85 dB. Energy from 8 kHz upward fell at all 162 transitions, with a median reduction of 21.7 dB across the six patches. Each measurement sums the high-frequency bin powers over 27 Hann windows of 256 samples centered on the transitions. Whole-phrase RMS moved by less than 0.02 dB. These results describe those particular sequences.

The L1 model uses separate 32 KiB four-way caches with 32-byte lines. The table compares 0.6.0 with 0.6.1 on call 128 after warming calls 0 through 127. Both stack layouts (1 and 312 bytes of padding) produced the same counts.

| Bass patch at call 128 | Instructions | Distinct data lines | L1 data misses | L1 instruction misses |
| --- | ---: | ---: | ---: | ---: |
| Held | 2,347 → 2,110 | 68 → 66 | 0 → 0 | 0 → 0 |
| Cutoff moved 7 samples earlier | 6,108 → 5,973 | 95 → 94 | 2 → 2 | 15 → 15 |
| Cutoff moved 32 or 160 samples earlier | 6,108 → 5,973 | 95 → 94 | 0 → 0 | 0 → 0 |

### ARM module SHA-256 values

| Build | SHA-256 |
| --- | --- |
| Retune branch `b9f28d0` | `d1b8b967f18b2ac624ed7a4b06ce7f1776fe27a296f118625e7baa5e6ff9be92` |
| 0.2.0 | `a4df36f0a9bf7040ef44d1b0a5a19690892f2bdfb37bf40623e32a7a3ae1cd15` |
| 0.3.0 | `1d3005eaa842784353c67f8130687d94a8bfac61e4fd6722871e7e604f4c95ee` |
| Articulation reference | `f4bf5b390e702469fde897f57d36267792bd3920301f0dd166b12742dbce2da7` |
| 0.4.0 | `48a163d2e05901a25890709b8375f39a3c109a754dc9874caf63c2ccaa3a553c` |
| Contour reference | `c8400ba8b463c0435a850a3d4f7bbdfa219d29090116e714aad141b4fd133d16` |
| 0.5.0 | `5636f646c0a1a4b4c43eea17652fade9ea02c689966b329923a21be2a235b092` |
| Harmony reference | `a452017369978a48fc498bb202fdf44f7dd906e9e69d48cfd30f2a9a3a11de4e` |
| 0.6.0 | `5717c6a2ccd678f2e2e483dea827a34904b9e69de704f421f687ad9ed4b17aef` |
| 0.6.1 | `11f3039401a7f2a6992ae4c4b7b4d1fa4e161a5f20e2d16d19000f8fdc6b2fc3` |
| 0.6.2 | `3db34962f9a4f3c1bfeb5a68457463c0a26929109754547fc63bdc5cd2ddcbfb` |
| 0.6.3 | `f876e4195b3d233bdb9765ee7de3b49116a03a24fe6cc36651a8325e48e9b408` |
| 0.6.4 | `76c3d39040011ac39093bccf308365ea59c5cfdfb43cf422c69689ab061abe2c` |
| 0.6.5 | `96fd53322df8a72f68f1d8daa69e95ccab343d855546bfdb4f2cd0ff371f8487` |
| 0.6.6 | `49a24dc0f01b53c613e3f60143ca520b73df0dca62ac5ff00ddd525ed34f0710` |

The separate voice benchmark returns `0661c22c`, `e38ae5f8` and `738c3908` after 1, 100 and 200 blocks. The ARM plug-in test checks all nineteen preset fingerprints. Desktop and unit tests cover block splits, output bounds, note ends, automation, live preset changes and state recall.

## Build

Desktop, then the conformance checker from a build of sp16plugins:

```sh
cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure
sp16plugins-check -j 3 build/Kerf.clap
```

The unit binary uses the `sp16-toolchain:gcc11-egl` image, which is a GCC 11.4 cross compiler for `arm-linux-gnueabi`, softfp, Cortex-A9, NEON, glibc 2.13:

```sh
docker run --rm -v "$PWD":/work -w /work --user "$(id -u):$(id -g)" \
  sp16-toolchain:gcc11-egl cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake
docker run --rm -v "$PWD":/work -w /work --user "$(id -u):$(id -g)" \
  sp16-toolchain:gcc11-egl cmake --build build-unit
sp16plugins-check --elf-only build-unit/Kerf.clap
```

`sp16plugins-check 0.2.0` reports 33 passed and 0 failed on the desktop build. The same check on the unit build under `qemu-arm -cpu cortex-a9` reports 33 passed and 0 failed, including bit-identical audio across block sizes 1, 37, random and 1..64 against blocks of 64, and `--elf-only` reports 9 passed and 0 failed. The engine test reports the same: scalar and NEON, bit for bit, on this machine and on the emulated Cortex-A9.

The newest glibc symbol the unit binary needs is `GLIBC_2.4`. It exports only `clap_entry` and links only `libc`, `libm` and the dynamic linker.

## Where the numbers come from

Documented by the standard or the template it is copied from: the block rules, the note wildcards, the choke of about 20 ms (Kerf uses 64 frames), the TPT state-variable coefficients (`k = 2 − 1.9·resonance`, so the filter does not oscillate on its own), the 10 ms parameter glide, and the screen extension.

Chosen here, and not taken from a particular instrument: one voice, last-note priority with a held-note stack, the 16-frame control period, a 32-bit phase with PolyBLEP on a saw or square edge and PolyBLAMP on a triangle corner, a DC-centered pulse, the per-waveform gains, the one-pole envelope, the squared resonance curve, the drive curve and its cutoff opening, the output ceiling above half scale, the Taylor pitch and cutoff curves, the voice trim of 1.15, filter envelope of ±5 octaves, pressure of 2 octaves, the sub oscillator, and oscillator 2's starting phase of 0.37.

The design leaves out hard sync, unison stacks, a wavetable and changes to the audio thread’s floating-point control register.

## Licence

Kerf's code is MIT licensed. The panel uses a small rasterized subset of Inter SemiBold under the SIL Open Font License 1.1. `release-docs/LICENSES.txt` includes its license and the notices for the code, CLAP headers and `sixteen/screen.h`. Maintainers can regenerate the glyphs with `tools/bake-panel-font.cpp` and FreeType and the header artwork with `tools/bake-panel-art.cpp` and an SVG-enabled build of Cairo. Neither library is required by the plug-in.
