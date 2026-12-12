# hdslave Kerf

A monophonic subtractive synthesizer for the Pioneer DJ TORAIZ SP-16, built to [sp16plugins](https://github.com/hdslave/sp16plugins) SPEC 0.2. The CLAP id is `com.hdslave.kerf` and the file is `Kerf.clap`. Both are permanent once a project has saved them. Kerf is a working name.

It is an original instrument. It is not a model of any commercial synthesizer.

## What the core can actually do

The SP-16's i.MX 6Quad runs four Cortex-A9 cores at 996 MHz. Each core has a 32 KiB instruction cache and a 32 KiB data cache, with 32-byte lines. The NEON unit is 64 bits wide, so a 128-bit operation issues as two beats, and there is no fused multiply-add: VFPv4 is not legal on this unit. A 64-frame callback at 44.1 kHz lasts 1.45 ms, and the plug-in shares that audio thread with the host.

The choices below are the ones that spend those limits on a subtractive voice instead of on overhead.

- **The phase is a 32-bit counter, batched four samples at a time.** A full cycle is 2^32, so advancing it wraps on its own and `phaseOf`/`phaseUnit` use exact single-precision power-of-two scaling (no `double` conversions). On the all-square low-pass path, oscillator 1, oscillator 2, and the sub share one 128-bit NEON register for phases and test all 24 edges across 4 consecutive samples in one vector compare (`(phase + 4*step) < 5*step`, plus `(phase + 4*step - pw) < 5*step`). When no edge hits (~88% of 4-sample groups), all three squares are constant across all four samples and mix once via NEON sign-mask XOR and pairwise add; PolyBLEP runs out-of-line only on edge groups. Pulse widths are DC-centered by folding the exact offset into lane 3 of the square mix vector at zero inner-loop cost. Saw, triangle, mixed, and multimode voices use a unified 4-sample NEON kernel (`vcvtq_n_f32_u32` fixed-point phase conversion, cold-path PolyBLAMP on triangle corners at `0` and `0.5`, and 4-wide saw skipping PolyBLEP away from wraps).
- **Filter coefficients, drive, envelope/boost, and TPT state stay in NEON registers across retunes.** `Voice` is packed into exactly 128 bytes (four 32-byte L1D cache lines, zero tail padding): line 0 holds 16-byte-aligned phase and step quads, line 1 holds 16-byte-aligned filter coefficient (`a1`, `a2`, `a3`, `k`) and target quads, line 2 holds 8-byte-aligned D-register pairs (`{s1, s2}`, `{boost, boostT}`, `{amp, fall}`, `{gainL, gainR}`), and line 3 holds cold control-rate fields. On AArch32, `coeff` (`q4`), `{s1, s2}` (`d12`), and `{amp, boost}` (`d13`) are pinned to callee-saved scalar-addressable registers so they survive retunes without spilling, and settled Sustain runs a fused zero-spill quiet loop with all constants held in registers. Each 4-sample batch advances a full-period 32-bit LCG noise vector in 3 NEON ops, converts and mixes pre-scaled noise, runs branchless `warm()` soft-clip 4-wide in 128-bit NEON, steps the TPT filter in place using single-beat 64-bit NEON for `{a1*s1, a2*s1}` and `{2*v1 - s1, 2*v2 - s2}`, and accumulates 4 stereo output frames in one NEON `vmla.f32` pass. AArch32 `vmla.f32` rounds the product then adds (matching scalar association); AArch64 uses separate multiply and add because its `vmla` is fused.
- **The sample loop is multiply-then-add.** The file is compiled with `-ffp-contract=off`. A block that shares one control frame matches a block that repeats that frame on every sample, bit for bit.
- **No wavetable.** A table big enough to be band-limited blows the data cache; that showed up as extra L1 misses on this core when it was tried in other plug-ins. Kerf's oscillators are PolyBLEP saws and DC-centered squares, and a PolyBLAMP triangle made from the phase. The 32-bit phase steps are computed with the pitch every 16 samples via `vcvtq_n_u32_f32`, and PolyBLEP/PolyBLAMP divides by the step only inside the cold edge path, so neither the inner loop nor the control tick pays for per-oscillator reciprocals.
- **Pitch, the filter and the LFO stay out of the inner loop.** Every 16 frames of that voice's own life, not of the host's block, the voice retunes. `glibc`'s `exp2f` and `tanf` on the unit's library are thousands of instructions, so block-invariant curves (detune and drive opening) run once per block and per-retune curves (oscillator 1 pitch and cutoff modulation) run in a single-beat 2-lane NEON `audioExp2_2` whose constants fit in one 32-byte L1D line, plus a reflected Taylor `tan`. Sixteen frames is short enough that a host splitting the block anywhere from 1 to 64 frames hears the same signal. When a settled sustain block cannot move its tune (no glide, and the LFO frozen or disconnected), the second and later retunes of the block are skipped once the first has synced the steps and targets; the free-running LFO phase still advances, so reconnecting the amounts hears the same phase.
- **One envelope, used twice.** The filter opens and closes with the amplitude envelope, scaled by Filter env, plus key tracking, an LFO and note pressure. The envelope is one multiply-add per sample toward its target, and it snaps to silence under −120 dB, which is what lets the plug-in sleep.
- **The hot state is one voice, in four data-cache lines.** A held note reads one control frame for the whole block, skips re-evaluating settled parameter ramps and `libm` cutoff/LFO rate conversions, and applies output level four samples at a time with NEON when under the half-scale knee. While a knob is still moving, each sample keeps its own frame, so a sweep does not change when the host splits the block.
- **The plug-in does not touch the floating-point control register.** NEON flushes subnormals on its own. DriftOS already sets flush-to-zero and default NaN on the audio thread. The scalar and NEON kernels were compared with those bits set.

A new note replaces the one sounding. With glide off, the envelope restarts. With glide on, the pitch moves and the envelope stays. Releasing the newest note returns to the previous held note. A choke fades in about a millisecond.

## The instrument

Two oscillators (saw, square, triangle), a square sub one octave down, and noise. The saw, square and triangle are scaled so they arrive at the filter at about the same loudness; a raw square is nearly twice as loud as a saw and used to jump the level every time the wave changed. A square is band-limited on the rising edge and at the pulse width, and the pulse is centered, so a narrow or wide width does not lean the level into the clipper. The triangle's corners are rounded only on the samples that land on a corner. The mix goes through a soft clip that stays linear on a quiet note and rounds a loud one, then a state-variable filter: low pass, band pass, high pass or notch. Drive also opens the filter by up to about eleven semitones, so the harmonics it adds are not all stranded above the cutoff.

The envelope is a one-pole curve. Attack, decay and release each arrive in about the time the knob names, and the decay and release keep a tail instead of falling in a straight line. The same curve opens the filter. Resonance is squared across the knob, so the middle of the dial is already a peak and the top stays short of oscillating on its own. As resonance goes up, a little level comes out of the body of the sound, the way a resonant low pass does, which keeps a bright patch from taking over the mix.

Filter coefficients ease across the 16-sample tuning period, so a sweep is not a staircase. The first sample of a note jumps straight to its cutoff.

One LFO, free or locked to the beat, the eighth or the sixteenth, moves pitch and the filter. Glide is from the pitch the voice is already at. Oscillator 2 starts a third of a cycle away from oscillator 1 so a second oscillator does not double the click. The output is centered. After Level, the sum is linear up to half scale and then eases toward a ceiling.

Channel pitch bend and channel pressure arrive as CLAP note expressions. Tuning is in semitones. Pressure opens the filter by up to two octaves. Neither is required.

Level is the headroom. At the default of −12 dB, the checker's one-second figure peaks at 0.143, about −17 dBFS, under the half-scale knee. A sustained saw, square and triangle at the same mix sit within about 1 dB of each other. Velocity is linear.

### Encoders

| Page | 1 | 2 | 3 | 4 | 5 | 6 |
| --- | --- | --- | --- | --- | --- | --- |
| Sound | Osc 1 | Osc 2 | Detune | Cutoff | Resonance | Level |
| Mix | Osc 1 mix | Osc 2 mix | Sub | Noise | Drive | Filter |
| Envelope | Attack | Decay | Sustain | Release | Filter env | Key track |
| Motion | Glide | LFO rate | LFO pitch | LFO filter | Pulse width | LFO sync |

The page on the unit is the filter pad (cutoff across, resonance up), the envelope, and the voice light. The big knob steps oscillator 1 through saw, square and triangle.

### Presets

`saw-pad`, `square-bass`, `keys`, `fifth`. The keys do not change. Saw Pad locks the LFO to the beat, which is the preset the conformance checker uses to see that the sound follows the tempo.

## Cost

Counted with `qemu-arm -cpu cortex-a9`. Guest instructions are retired instructions between two markers around the voice, not cycles. Cache misses are a model of the 32 KiB four-way L1, warmed across earlier callbacks and read on callback 128. A physical SP-16 has not been timed, and the result has not been listened to.

The scene is one voice, both oscillators square, sub and noise on, low pass. The note-start block of this scene hashes to `0661c22c` (100-block hash `e38ae5f8`, 200-block hash `738c3908`).

| Callback, 64 frames at 44.1 kHz | Guest instructions | L1 data misses | L1 instruction misses | Distinct data lines |
| --- | --- | --- | --- | --- |
| Note start (block 0, moving boost) | 5,060 | not measured | not measured | not measured |
| 100-block average (attack → decay → sustain) | 3,256 | not measured | not measured | not measured |
| Held note, callback 128 | 2,955 | 0 | 0 | 61 |

At 996 MHz, 2,955 instructions are 0.003 ms if the core retires one instruction per cycle, against a 1.45 ms period. A second held key does not start a second voice. The samples between retunes are the filter, the drive, the envelope and the coefficient glide. A held note also skips writing a fresh control frame for every sample; that write sits outside these markers.

A settled sustain block with no glide and the LFO frozen (`lfoStep` 0) or disconnected (both amounts exactly zero) skips its redundant retunes: about 430 fewer guest instructions per 64-frame block (~15% on square low-pass, ~9% on saw low-pass, ~7% on multimode), counted with `qemu-arm -cpu cortex-a9` at the `renderVoice` markers against the same scenes without the skip. Blocks that still retune pay 4 instructions for the dispatch. Every scene hash is unchanged.

## Build

Desktop, then the conformance checker from a build of sp16plugins:

```sh
cmake -S . -B build && cmake --build build
./build/kerf-engine-test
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

Left out on purpose: a second envelope, hard sync, unison stacks, a wavetable, and any change to the thread's floating-point control register.

## Licence

MIT. `release-docs/LICENSES.txt` carries the notices for this code, the CLAP headers and `sixteen/screen.h`. The page uses the template's 5×7 font.
