# hdslave Kerf 0.7.0

**Downloads** · [SP-16 0.7.0](https://github.com/hdslave/kerf/releases/download/v0.7.0/Kerf-0.7.0-SP-16.zip) · [Latest SP-16 release](https://github.com/hdslave/kerf/releases/latest). The file is `Kerf-<version>-SP-16.zip`. For 0.6.8 and earlier it is `hdslave-Kerf-<version>-SP16.zip`.

**Current release [0.7.0](https://github.com/hdslave/kerf/releases/tag/v0.7.0)** brings the panel over the knobs, stereo stacks, more filters, the modulation matrix, 31 additional presets, plain reset values and controls that stay under the finger. It has not run on a physical SP-16 yet. 0.6.8 added Umber Saw and Flare Saw Alt.

**Try it in a minute.** Load Square Bass. Tap **Osc → Unison 1** and set K1 to **5 voices**. Widen the sound with K4. Tap **Filter → Filter A** and turn K1 to **Ladder 24**. Tap **Matrix → Mod 1+2** and set K1 to **Env 2**. Tap **Pick** over K2, then tap the framed column over **Cutoff**. Bring K3 up to **+28%**. Adjust the attack and decay on **Env → Env 2** to hear the sweep change.

A monophonic subtractive synthesizer with stereo output for the Pioneer DJ TORAIZ SP-16, built to [sp16plugins](https://github.com/PimpMySP16/sp16plugins) SPEC 0.2. The CLAP id is `com.hdslave.kerf` and the file is `Kerf.clap`. Both are permanent once a project has saved them. Kerf is a working name.

It is an original instrument. It is not a model of any commercial synthesizer.

![Kerf's Play view inside DriftOS with Square Bass: two square waves, detune, the low-pass filter and level, each over its own knob](docs/kerf-panel.png)

## What the core can actually do

The SP-16's i.MX 6Quad runs four Cortex-A9 cores at 996 MHz. Each core has a 32 KiB instruction cache and a 32 KiB data cache, with 32-byte lines. The NEON unit is 64 bits wide, so a 128-bit operation issues as two beats, and there is no fused multiply-add: VFPv4 is not legal on this unit. A 64-frame callback at 44.1 kHz lasts 1.45 ms, and the plug-in shares that audio thread with the host.

The choices below are the ones that spend those limits on a subtractive voice instead of on overhead.

- **Oscillators advance in four-sample groups.** Unsigned 32-bit phase counters wrap at one cycle. On the square bass path, one vector holds the three oscillator phases. If there are no edges in the group, the square mix needs just one calculation. Other waveforms use NEON across time. When a pulse width moves, each sample tests its own edge position. Muting oscillator 2 skips waveform work while its phase keeps running.
- **The original voice core fits in 128 bytes.** The four 32-byte lines hold phases and steps, filter coefficients and targets, filter state with boost, envelope and centered gain, and the remaining control and noise state. On ARM, the mixer can advance four samples of automation together. The noise generator carries state across tuning periods. The recursive filter still runs in sample order. The voice writes directly to the left output. Only a silent tail needs clearing. One gain and ceiling pass writes the centred signal to both channels. Stereo rendering uses additional instance storage, including four 4,096-sample delay lines for the comb filters. Changing a model discards delay history without clearing the buffers in the audio callback.
- **The sample loop is multiply-then-add.** The file is compiled with `-ffp-contract=off`. A block that shares one control frame matches a block that repeats that frame on every sample, bit for bit.
- **No wavetable.** A table big enough to be band-limited blows the data cache; that showed up as extra L1 misses on this core when it was tried in other plug-ins. Kerf's oscillators are PolyBLEP saws and DC-centered squares, and a PolyBLAMP triangle made from the phase. The 32-bit phase steps are computed with the pitch every 16 samples via `vcvtq_n_u32_f32`, and PolyBLEP/PolyBLAMP divides by the step only inside the cold edge path, so neither the inner loop nor the control tick pays for per-oscillator reciprocals.
- **Control-rate tuning runs every 16 samples.** Every 16 frames of that voice's own life, not of the host's block, the voice retunes. `glibc`'s `exp2f` and `tanf` on the unit's library are thousands of instructions, so Kerf reuses detune and drive opening while the controls are steady and per-retune curves (oscillator 1 pitch and cutoff modulation) run in a single-beat 2-lane NEON `audioExp2_2` whose constants fit in one 32-byte L1D line, plus a reflected Taylor `tan`. Sixteen frames is short enough that a host splitting the block anywhere from 1 to 64 frames hears the same signal. A fresh set of coefficients always takes a real tuning tick. When the pitch, filter and modulation inputs are stationary, a voice can then reuse those targets across callbacks. LFO 1 keeps running while its depth is zero. Filter FM uses the oscillator signal at audio rate. Changing the voicing, pitch bend or filter invalidates the relevant cached values.
- **Linked or independent filter movement.** By default the filter follows the amplitude envelope, scaled by Filter env, plus key tracking, an LFO, note pressure and optional velocity modulation. The optional filter decay runs on the same 16-frame clock as pitch. The amplitude envelope is one multiply-add per sample toward its target, and it snaps to silence under −120 dB, which is what lets the plug-in sleep.
- **Control updates follow the voice clock.** Held notes reuse prepared control values. Patch edits, note changes, expression and LFO timing invalidate them. Pitch and filter ramps advance with the sample clock, and Kerf converts cutoff to Hz on voice ticks. Changes to oscillator mix, drive and pulse width still reach the filter input every sample. A centered voice needs one output level and ceiling calculation for both channels. NEON checks 16 samples together at a steady level and four at a time during a ramp.
- **The plug-in does not touch the floating-point control register.** NEON flushes subnormals on its own. DriftOS already sets flush-to-zero and default NaN on the audio thread. The scalar and NEON kernels were compared with those bits set.

A new note takes priority. Releasing it brings back the last key still held. A choke fades in about a millisecond. If a new attack cuts short a release or choke, Kerf sends NOTE_END for the old note at the incoming attack. A choke for an unrelated key leaves the tail alone.

Pitch bend and channel pressure follow the note’s MIDI channel. Each held note remembers its own tuning and pressure, including changes you make while a newer note is playing.

## The instrument

Two oscillators feed one note with a tunable sub and noise. Each main oscillator can spread across the stereo field. The sub starts one octave down on a square wave. Each main oscillator can morph from a saw, square or triangle to a second shape, including sine. The saw, square and triangle are scaled so they arrive at the filter at about the same loudness; a raw square is nearly twice as loud as a saw and used to jump the level every time the wave changed. A square is band-limited on the rising edge and at the pulse width, and the pulse is centered, so a narrow or wide width does not lean the level into the clipper. The triangle's corners are rounded only on the samples that land on a corner. The mix goes through a soft clip that stays linear on a quiet note and rounds a loud one, then the selected filters. The default state-variable filter offers low pass, band pass, high pass and notch. Drive also opens the filter by up to about eleven semitones, so the harmonics it adds are not all stranded above the cutoff.

**Drive curve** has two settings. Classic is the original response and the default for existing projects. Smooth uses a gentler cubic with a 0.18 coefficient and clamps the input at ±1.36, before the curve turns back. Its output gain is the Level gain divided by one plus normalized Drive. This reduces level jumps but loudness still depends on the patch. The curve and gain move over 10 ms. Switching curves keeps the same filter opening.

**Input trim** lowers all four sources together by up to 12 dB before Drive. Trim uses the existing 10 ms mix ramps and leaves the filter opening and stored mix settings alone. Lower it for less saturation, then use Level to match loudness. Start at −6 dB on driven saws or squares. A triangle can sound different with less drive, so compare both settings.

**Velocity to cutoff** darkens softer hits by up to four octaves. At a depth of three octaves, half velocity lowers cutoff by 1.5 octaves. Full velocity leaves cutoff unchanged. The calculation runs when the active note or the depth changes. Pressure and the filter envelope still work independently.

The envelope is a one-pole curve. Attack, decay and release each arrive in about the time the knob names, and the decay and release keep a tail instead of falling in a straight line. The same curve opens the filter when Filter decay is set to Linked. Resonance is squared across the knob, so the middle of the dial is already a peak and the top stays short of oscillating on its own. As resonance goes up, a little level comes out of the body of the sound, the way a resonant low pass does, which keeps a bright patch from taking over the mix.

Filter coefficients ease across the 16-sample tuning period, so a sweep is not a staircase. The first sample of a note jumps straight to its cutoff.

LFO 1, free or locked to the beat, the eighth or the sixteenth, moves pitch and the filter. Glide is from the pitch the voice is already at. Oscillator 2 starts 37% of a cycle ahead by default. The factory patches start centred. After Level, the sum is linear up to half scale and then eases toward a ceiling.

Channel pitch bend and channel pressure arrive as CLAP note expressions. Tuning is in semitones. Pressure opens the filter by up to two octaves. Neither is required.

Level is the headroom. At the default of −12 dB, the checker's one-second figure peaks at 0.143, about −17 dBFS, under the half-scale knee. A sustained saw, square and triangle at the same mix sit within about 1 dB of each other. Velocity scales the amplitude linearly.

### Trigger

**Pitch start** shifts both oscillators and the sub at the beginning of a note. Set it above zero for a downward sweep or below zero for a scoop. The range is ±36 semitones. **Pitch decay** sets how long it takes the initial offset to shrink to 1% of its starting value, from 1 ms to 5 s. The offset advances on the existing 16-frame tuning clock. It has its own decay, independent of the filter envelope, glide and pitch bend. A zero starting offset disables the sweep.

**Osc 2 phase** sets the starting point of the second oscillator, from 0% to 100% of a cycle. Both ends align it with oscillator 1. Try 25% with equal pitches for a different harmonic balance. These three controls latch at the next attack, so a step lock on a held note cannot jump phase or restart a sweep.

**Trigger** controls how a new key joins a held note. A fresh phrase always starts an attack. Returning to an earlier held key keeps the envelopes moving.

| Trigger | Glide off | Glide on |
| --- | --- | --- |
| Auto | New attack | Connected notes with a slide |
| Legato | Connected notes with an immediate pitch change | Connected notes with a slide |
| Retrigger | New attack | New attack with a slide from the previous base pitch |

A new attack restarts the oscillators, amplitude, pitch and filter envelopes, filter state and LFO. Legato carries them forward.

### Filter Env

**Filter decay** starts at Linked. Turn it up to let the filter move independently of amplitude. The time from 1 ms to 5 s describes the fall to 1% of the initial modulation. A positive **Filter env** gives a bright attack over a sustained note. A negative amount starts dark and opens toward the cutoff setting. A zero amount leaves the cutoff alone.

**LFO phase** sets the starting point of the triangle wave. Try 50% with a beat-synced filter to move the bright part of each pulse by half a cycle. Both 0% and 100% start at the same point. Filter decay and LFO phase latch on a fresh attack. Connected notes keep the current sweep running.

**Note blend** smooths a change of key while the voice is sounding, including a return to a held key or a new attack during release. Choose Off, 8, 16 or 32 samples. At 44.1 kHz the longest setting lasts 0.73 ms. It interpolates from the last output sample to the incoming note and adds no delay or second voice. It leaves the first attack from silence alone. A change of length applies to the next transition.

### Tuning

Kerf can play a three-note chord from one key. Set **Osc 2 interval** and **Sub interval** in semitones relative to oscillator 1. Both span −24 to +24. **Detune** adds its usual continuous offset to oscillator 2. Raise **Osc 2 mix** and **Sub** so both notes are audible.

| Sound | Osc 2 interval | Sub interval |
| --- | ---: | ---: |
| Original voicing | 0 | −12 |
| Major triad | +4 | +7 |
| Minor triad | +3 | +7 |
| Open fifth with deep bass | +7 | −24 |

**Tuning** defaults to Equal, which uses twelve equal steps per octave. Pure uses fixed ratios to the played note. With Detune at zero, a major third is 5/4, a minor third is 6/5 and a fifth is 3/2. For a 220 Hz root, the major triad is 220, 275 and 330 Hz. The root still follows the host's pitch bend and glide. High notes remain subject to the oscillator frequency ceiling.

The two intervals and tuning latch on the next fresh attack. For a chord change on every sequencer step use Retrigger. Legato carries the voicing through connected notes. All three oscillators share one amplitude envelope, drive and filter routing. Kerf still plays one voice with last-note priority.

### Shaping the oscillators

![The Osc 1 page with a square base and a synced blend of triangle and saw](docs/kerf-oscillator.png)

Choose **Osc → Osc 1** or **Osc 2**. Read the columns from left to right.

1. **Base** selects saw, square or triangle.
2. **Target** sets the other end of the morph. Tap for sine, triangle, saw or square. Drag to blend neighbouring shapes. The percentage shows your position across the whole range.
3. **Morph** sets how much of the target you hear. For a pure sine, tap Target until it reads Sine, set Morph to 100% and switch Warp off. At 0%, changing Target leaves the sound alone.
4. **Mix** sets the level of this oscillator. FM uses the other oscillator even if its mix is zero.
5. **Warp** reshapes the result.
6. **Amount** sets the depth of the selected warp. Both share the last picture, which shows the combined shape before the filter.

On **Sub + Noise**, K1 chooses square, sine, triangle, saw or pulse. K2 sets the pulse width from 12.5% to 50% and only affects Pulse. K3 tunes the sub and K4 sets its level. K5 selects white, pink or band-pass noise. Raise K6 to hear it.

### Warp

Each oscillator can reshape its own wave before the mix, with no wavetables. **Osc 1 warp** and **Osc 2 warp** pick a mode, and **Osc 1 warp amount** and **Osc 2 warp amount** set how far it goes. Both modes start Off. With warps off, morph at zero, a square sub and white noise, Kerf uses the original signal path.

| Mode | At full amount |
| --- | --- |
| Sync | The wave plays up to 16 times in each cycle of the oscillator and restarts with it: the hard-sync sweep. |
| Window sync | Sync faded in and out across each cycle, so the restart has no step. |
| Bend + / Bend − | The start of each cycle runs up to 8 times faster (Bend +) or slower (Bend −), and the end makes up the difference. |
| Asym + / Asym − | The first half of the wave takes 5% of the cycle (Asym +) or 95% of it (Asym −). |
| Squeeze | The whole wave plays in the first tenth of the cycle, then the oscillator rests at zero for the remainder. |
| FM | The other oscillator moves this one's phase by up to two cycles either way. Osc 2 follows oscillator 1's current sample. Osc 1 follows oscillator 2's previous one, which can carry over from the preceding note. |
| Quantize | The output rounds to steps of 1/128 of the peak at the lowest amount, coarsening to steps of 1/2. |

Each jump a warp makes gets the same polynomial edge correction as the plain waves, at the speed the warped wave is actually moving. Quantize is the exception: its steps are the effect. Warp settings take effect at once, mid-note included, and the result does not depend on the host's block size.

### Stereo unison

![Unison 1 with five voices and 94 percent stereo width](docs/kerf-unison.png)

**Unison 1** and **Unison 2** set up the two oscillators independently. K1 selects Off (one oscillator) or two through eight voices, and a tap on the ladder over it picks a number at once. K2 sets the detuning of the outer voices up to a semitone in each direction. K3 blends the extra voices into the main oscillator. The wide picture over K2 and K3 sets both with one finger, detune across and blend up, and shows the pitch and level of each voice. K4 spreads the stack left and right. K5 offsets the starting phases, and K6 pans the whole stack. Pan works even with a single oscillator. Width at zero keeps a stack together.

The sub and noise each run once. The two main oscillators drive cross-modulation even when their stacks have different sizes. The side voices follow the opposite main oscillator for FM. With a mono output bus Kerf averages the left and right channels.

### Filters

**Filter A** starts in Classic. Use the LP, BP, HP and NT keys over the filter's picture, or the Filter setting on Mix, to select its low-pass, band-pass, high-pass or notch response. Other models include the two- and four-stage ladders (Ladder 12 and Ladder 24), an asymmetric Diode filter, Comb + and Comb −, Formant and a four-stage Phaser. A drive pushes the filter input. A FM uses Osc 1 to move cutoff at audio rate. A mix blends the original input with the filtered signal.

**Filter B** starts Off. Select one of the four classic responses or seven additional models. K2 sets drive. K3 and K4 control cutoff and resonance. K5 chooses the routing. In **Serial**, B processes the output from A. In **Parallel**, both filters hear the same signal. In both cases K6 fades from the A output to the B output. Turn B mix down to zero to bypass B.

### Mod matrix

![The matrix with one route from Env 2 to Cutoff and one from LFO 2 to Unison 1 width](docs/kerf-matrix.png)

All eight routes are on the screen at once. Each page puts two of them on the knobs: K1, K2 and K3 are the source, target and signed depth of the left route, and K4, K5 and K6 those of the right one. A green edge marks these two. Touch any other route to bring it to the knobs. The same touch can go on to change it: drag its source or depth, or tap its target.

![Picking a target: every setting on the Sound page that a route can move has a green frame](docs/kerf-pick.png)

- **Choose a target by touch.** Tap a route's target, which reads **Pick** while it is empty. Kerf opens the Sound page, puts **Pick a target** in the top row, frames every setting that a route can move and dims the rest. Tap one, or open another page and tap one there. You can also slide from the page's name onto the setting. Kerf returns to your route with the target selected. **Cancel**, in place of the name, returns without a change.
- **Choose by encoder.** Turn K2 or K5 through all 43 targets, including pitch and master pan. You can also drag on the target.
- **Set depth.** A negative depth reverses the movement. Zero removes the route from processing and keeps its assignment. Amounts sent to a shared target add together. K6 on **Macros** scales all eight depths at once.

Choose among 17 sources. Velocity, key, pressure, Wheel and a random value per attack join the amp and filter envelopes, two more envelopes, four LFOs and four macros. Wheel is a mappable parameter on **Macros**. Kerf accepts CLAP note expressions for pitch bend and pressure and does not directly consume MIDI CC1.

**Env 2** and **Env 3** add Delay and Hold to attack, decay, sustain and release. **LFO 2–4** gives each LFO a wave and rate. Choose sine, triangle, saw, square, ramp or sample and hold. Only assigned extra envelopes and LFOs advance. Modulation is evaluated every 16 voice samples. LFO rate modulation uses the previous tick to allow a rate to modulate itself.

### Encoders

**Every setting stands over its knob.** The panel has six columns, at the same places as the six readouts under it, and K1 to K6 run from left to right. Settings that make one shape share a wider picture: the stages of an envelope, or cutoff and resonance. The readouts already name each setting and show its value, so the panel draws only what it does. A thin grey line shows a setting that another one holds back, such as the warp of an oscillator whose Amount is 0%, or the voices of a stack that is off. It moves with its knob, so you can see what you are about to bring in. The routes are the exception, because all eight are shown and only two are on the knobs.

![The Tuning page, set to a major triad](docs/kerf-tuning.png)

The four views after Play are **Osc**, **Filter**, **Env** and **Matrix**. Each contains six pages. The big knob visits them in the order below. Existing host page numbers are preserved. The Sound page has the knob order of 0.6.8. On Sound, Drive and Filter env, the cutoff and resonance knobs turn the filter that the panel shows, A or B.

| View | Page | K1 | K2 | K3 | K4 | K5 | K6 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Osc | Osc 1 | Base | Target | Morph | Mix | Warp | Amount |
| | Unison 1 | Voices | Detune | Blend | Width | Phase | Pan |
| | Osc 2 | Base | Target | Morph | Mix | Warp | Amount |
| | Unison 2 | Voices | Detune | Blend | Width | Phase | Pan |
| | Sub + Noise | Sub shape | Sub width | Sub tune | Sub mix | Colour | Noise mix |
| | Tuning | Osc 2 tune | Sub tune | Osc 2 mix | Sub mix | Detune | Tuning |
| Filter | Filter A | A type | A drive | Cutoff | Resonance | A FM | A mix |
| | Filter B | B type | B drive | B cutoff | B resonance | Routing | B mix |
| | Drive | Curve | Drive | Cutoff | Resonance | Sub mix | Level |
| | Dynamics | Input trim | Velocity to cutoff | Cutoff | Filter env | Drive | Level |
| | Mix | Osc 1 mix | Osc 2 mix | Sub mix | Noise mix | Drive | Filter |
| | Sound | Osc 1 | Osc 2 | Detune | Cutoff | Resonance | Level |
| Env | Amp env | Attack | Decay | Sustain | Release | Filter env | Key track |
| | Filter env | Filter decay | Filter env | Cutoff | Resonance | LFO phase | Note blend |
| | Env 2 | Delay | Attack | Hold | Decay | Sustain | Release |
| | Env 3 | Delay | Attack | Hold | Decay | Sustain | Release |
| | LFO 1 | LFO rate | LFO sync | LFO pitch | LFO filter | Glide | Width |
| | Trigger | Pitch start | Pitch decay | Osc 2 phase | Trigger | Glide | Attack |
| Matrix | Mod 1+2 | Source 1 | Target 1 | Depth 1 | Source 2 | Target 2 | Depth 2 |
| | Mod 3+4 | Source 3 | Target 3 | Depth 3 | Source 4 | Target 4 | Depth 4 |
| | Mod 5+6 | Source 5 | Target 5 | Depth 5 | Source 6 | Target 6 | Depth 6 |
| | Mod 7+8 | Source 7 | Target 7 | Depth 7 | Source 8 | Target 8 | Depth 8 |
| | Macros | Macro 1 | Macro 2 | Macro 3 | Macro 4 | Wheel | Mod depth |
| | LFO 2–4 | LFO 2 wave | Rate 2 | LFO 3 wave | Rate 3 | LFO 4 wave | Rate 4 |

### Playing from the panel

**Play** shows the Sound page at full height. It keeps the two oscillators, detune, the filter and the level within reach on the 780 × 285 screen. A bright edge around an oscillator shows which one the big knob controls. The light beside the name stays lit through the release.

| Column | Gesture |
| --- | --- |
| Osc 1 / Osc 2 | Tap to cycle the base wave, or drag to step through the waves. At 100% Morph, tap to cycle the target instead. Push the big knob to switch oscillators without changing the sound. Turn it to step through waveforms. |
| Detune | Drag to move oscillator 2 away from oscillator 1. The silver wave runs ahead of the green one or falls behind it. |
| Cutoff and Resonance | Drag across the graph for cutoff and up for resonance. Tap LP, BP, HP or NT for low-pass, band-pass, high-pass or notch. When either filter uses another model, the names of filters A and B take their place. Tap one to show that filter here, then drag in the graph to move it. K4 and K5 follow. |
| Level | Drag to change output gain. The thin line marks 0 dB. |

Read the front edge of each graph. The lines behind an oscillator show its way to the morph target, and those behind the filter repeat its shape for depth. The round handle shows base cutoff and resonance before modulation. The graphs illustrate settings, so the display stays still when no controls change. Smaller host canvases show the filter and, where there is room, the two oscillators.

### Editing by touch

![The Filter A page with Ladder 24](docs/kerf-editor.png)

Tap **Osc**, **Filter**, **Env** or **Matrix**, then a page on the row below it. The 24 pages reach all 118 parameters. Kerf asks the host to select the page for K1–K6 when you tap it or return to the track. If you changed the encoder page separately, tap the page or the view again to bring it back. Older DriftOS builds may require switching to **Play** and back. Turn the big knob to browse one page per detent. Press it or tap **Play** to return to the performance view and the Sound page. Opening the panel on **Play** selects that page too. From Play, the view you used last opens on the page you left.

- A finger in a column turns the knob under it. The edge of the picture lights up, with a short line over the knob that you hold. Drag right or up to increase a value. The first four pixels of motion determine the direction. The control stays selected if your finger crosses another column.
- Where one touch sets two values, the round cursor comes to your finger and stays there. That goes for cutoff and resonance, for detune and blend on the Unison pages, and for decay and amount on Filter env. Zero is easy to find in the middle of an amount that goes both ways.
- Whatever else you can take hold of stays under the finger too: faders, the white dots and the depth of a route. If the finger runs past the end, the handle waits there until it comes back. Any other drag takes 160 pixels for the whole range.
- **SHIFT + tap** on a readout resets that setting in DriftOS. Kerf answers with a plain value, such as 0, 100%, 1.00 kHz or 5 ms, whatever the sound started from.
- For **fine adjustment**, start a continuous drag, then move 36 pixels away from that line. While **Fine** is visible, the same travel makes one eighth of the change. Return to the original line for normal speed.
- Tap a setting with a list of choices to cycle through them, or drag to step through them. A tap may slide by up to 23 pixels here, because a finger on the SP-16's screen rarely lifts where it landed. Close to the edge of the panel there is less room, and a slide all the way to the edge is a drag as well. Interval controls move in semitones.
- Picking a page leaves the sound untouched. Edits to the sound mark the plug-in state for the host to save.

The space between the boxes is transparent, so the host's own page shows through and the panel follows its theme. The keys have the grey of DriftOS's SP-16 CLASSIC theme. The UI thread paints only changed regions between full page transitions. The [Kerf wordmark](docs/kerf-logo.svg) ([large](docs/kerf-artwork.png)) and the contour lines behind the pictures come from [the artwork tool](tools/bake-panel-art.cpp). The module stores the wordmark as RGB565 and the light of the contours in four bits a pixel, for a canvas of up to 832 by 296 pixels. A larger canvas repeats them. Graphs are drawn directly into the host canvas.

### Presets

Kerf has **50 factory sounds**. In the DriftOS preset list, look for **Prism** for 12 new instruments or **Plus** for stereo variations on each of the 19 originals. Load the unprefixed name to get the original sound and processing cost. The original keys, values and order are unchanged.

**Start with Prism 01 Tideglass.** Hold a note and open **Matrix → Macros**. Turn K1 for cutoff and K2 for stereo width. Add the octave with K3 and bring up the phaser with K4. K5 is Wheel. Turn K6 down to hear the patch without the eight matrix routes. K1 and K2 have the same jobs across Prism.

The [factory guide](docs/presets.md) lists the stacks, filters, routing and playing tips for all 31 additions. Factory patches live inside Kerf. Each load sets all 118 controls, so switching back to an original clears the stereo and modulation settings.

#### Original sounds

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

State version 1 keeps the CLAP id, filename, preset keys and all original parameter IDs. Missing fields load their defaults. IDs 35–37 set Osc 2 interval, Sub interval and Tuning (0, −12 and Equal). IDs 38–41 set the two warp modes and amounts (Off and 0%). IDs 42–45 set each oscillator’s target and morph (Sine and 0%). IDs 46–48 set Sub shape, Sub width and Noise colour (Square, 12.5% and White). The width setting only affects Pulse. IDs 49–60 add unison and pan, 61–70 the filters, 71–88 the envelopes and LFOs, 89–94 the macro controls and 95–118 the eight routes. Older states restore with the new processing bypassed.

## Cost

The counts cover complete CLAP process calls with events, using GCC 11.4 and `qemu-arm -cpu cortex-a9` at 44.1 kHz. Most calls use 64 frames. The split tests also exercise shorter blocks. Hardware timing and listening still need a physical SP-16 check.

**0.7.0.** Original patches take the original mono path. A second path handles oscillator warps, morphs and additional sub and noise shapes. The stereo path runs only for active stacks, oscillator pan, filter extensions or completed routes with nonzero depth. It reuses stack tuning and weights, accumulates stereo samples in NEON and updates only one filter history while the input is centred and no comb is selected. A voice that has already spread keeps both histories until reset. Inactive routes never enter the modulation loop. A host load or touch edit marks only the groups of six parameters that need checking.

| ARM test | Workloads | Reference instructions | Development instructions | Peak per call |
| --- | ---: | ---: | ---: | ---: |
| Established suite against 0.6.8 | 256 | 583,342,101 | 573,918,387 (−1.62%) | 24,288 → 23,881 |
| All 19 factory sounds against 0.6.8 | 57 | 127,032,392 | 124,671,456 (−1.86%) | 19,547 → 19,397 |
| Warps against the preceding development build | 181 | 372,674,762 | 368,829,514 (−1.03%) | 31,311 → 31,137 |
| Morph, sub and noise against that build | 16 | 54,534,738 | 54,219,826 (−0.58%) | 44,031 → 43,606 |

Every reference audio hash and all 19 preset fingerprints matched. All 139,988 calls in the established suite and 42,294 in the factory suite used fewer instructions than in 0.6.8. The suites overlap. Compared with the earlier development build, 38 calls in the established suite cost up to three extra instructions. Of the warp and shape calls, 3,942 and 695 respectively cost more, with maximum increases of 51 and 68 instructions.

**Panel redraw cost.** The panel over the knobs draws more than the cubist one. Apart from corrected repaints, the current build draws the same pictures as the first one with about 58% fewer instructions. These are guest instructions under Cortex-A9 QEMU, in millions:

| Redraw | Cubist panel | Over the knobs, first build | Now |
| --- | ---: | ---: | ---: |
| All of Play | 1.19 | 4.29 | 2.00 |
| Turning a page, mean of 24 | 0.82 | 2.82 | 1.19 |
| Turning a page, highest | | 4.17 | 2.04 |
| Cutoff on Play | 0.24 | 1.17 | 0.47 |
| A drag on the Unison picture | | 3.30 | 1.21 |

A call with nothing to draw takes about 3,000. All of this runs on the UI thread. The audio path is the same: across seven suites, all 700 workload audio hashes and the instruction counts of all 388,824 calls of the first build match the cubist panel's build. These suites overlap. The audio functions of the current build compile to the same instructions as the first build's, and the ARM plug-in test returns the same 19 preset fingerprints. The counts do not predict hardware timing.

**Factory banks.** Against the preceding 0.7.0 panel build, adding Prism and Plus preserved the audio hashes of all 530 workloads and the instruction count of every one of the 274,524 calls across the five suites. This includes the 19 original presets. Kerf expands the new settings on the main thread when loading a sound. In a separate eight-note test with 64-frame calls, Prism originally averaged 54,844 to 119,754 instructions per call depending on the patch (Tideglass peaked at 125,904). After vectorizing the stereo synthesis, filter and oscillator runs, Prism averages 21,192 to 35,953 instructions per call and Tideglass peaks at 42,926. Original Square Bass remains at 3,832 on the same test.

**Cost of new sounds.** In a separate 64-frame test of Square Bass with automation, the original patch averaged 6,474 instructions per call. Four voices on the first oscillator averaged 15,779 (down from 35,366). Eight on both averaged 22,608 (down from 58,980). A deliberately heavy patch with both eight-voice stacks, two bends, morphs, pulse sub, pink noise, two filters and eight routes peaked at 96,467 (down from 250,254). Across the seven ARM suites against the preceding ready-made-contours build, all audio hashes matched, both original mono suites were unchanged on every call (139,988 and 42,294 calls), warps fell from 368,829,514 to 335,476,876 instructions (−9.04%), morph/sub/noise from 54,219,826 to 44,102,010 (−18.66%), the 50-preset bank suite from 2,165,720,392 to 923,837,776 (−57.34%, peak 138,989 → 51,568) and the stereo/stress suite from 146,863,314 to 59,991,884 (−59.15%). These are guest instruction counts. Device timing and the available budget alongside other tracks still need a unit test.

The ARM build groups hot functions by replaying address traces at both 4 KiB alignments in a model of the Cortex-A9’s separate 32 KiB four-way L1 caches with 32-byte lines. In the stereo build before the panel redesign, at the default test placement, instruction misses from call 48 onwards fell from 55,646 in 0.6.8 to 38,830. Data misses fell from 31,626 to 31,396. Individual calls and placements vary.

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
| 0.6.7 at `a105e33` | `17abcbab80933ffebcab388f7f1478e8867f4638ec1fb8fb252ed842b5db4132` |
| 0.6.8 at `4f1fc6d` | `7fb2d4f40817145dc86d972055aff8aa42062c548cf11f886e65d7dea02b0f7c` |
| Warp prototype | `41375c8fb4023ef9276219cdb4993a1f3f9d522ac99d86aa8d069dd72ddaf43a` |
| 0.7.0 before stereo | `381806419ddac27dace00e2a989c17e1577e7efc76d2e67762d6f7e2bf9389b8` |
| 0.7.0 stereo before the panel redesign | `a55c9b9ceff8c9dc729902329c923f914ab73d790278a807375200fab4b33144` |
| 0.7.0 cubist panel | `fef3ce1d7ef1902bf81745053a9a98e6bfb882acba85fdc5e714ffdfd16696a5` |
| 0.7.0 panel over the knobs | `ec809a5ccc321957a498eabfa05fcba17d647baf5ae98e0b9f61146ac367016a` |
| 0.7.0 panel over the knobs, faster drawing | `e8b48f067aebb027292a5a2744ad99eb45e4d08e2415d0539b2f204cffa9b381` |
| 0.7.0 panel over the knobs, ready-made contours | `ee2723fe4bf915d0a65a495b5258a6b9948559d38252e39bb2e06fbfee4a84ad` |
| 0.7.0 vectorized stereo and oscillator runs | `6d60c37ffa85d3e9c02b9b5b9c8e8aa34e564d99e570f714997b1508b49a15f8` |
| 0.7.0 release at `7320f50` | `6d60c37ffa85d3e9c02b9b5b9c8e8aa34e564d99e570f714997b1508b49a15f8` |

The separate voice benchmark returns `0661c22c`, `2f269262` and `738c3908` after 1, 32 and 200 blocks. The ARM plug-in test checks all nineteen preset fingerprints. Desktop and unit tests cover block splits, output bounds, note ends, automation, live preset changes and state recall.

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

The release ZIP, `build-unit/Kerf-<version>-SP-16.zip`, takes its version from `CMakeLists.txt`:

```sh
docker run --rm -v "$PWD":/work -w /work --user "$(id -u):$(id -g)" \
  sp16-toolchain:gcc11-egl cmake --build build-unit --target sp16-zip
sp16plugins-check --zip build-unit/Kerf-<version>-SP-16.zip
```

`sp16plugins-check 0.2.0` reports 35 passed and 0 failed on the desktop build. The combined `--unit` check under `qemu-arm -cpu cortex-a9` reports 42 passed and 0 failed, including bit-identical audio across block sizes 1, 37, random and 1..64 against blocks of 64, and `--elf-only` reports 9 passed and 0 failed. The engine test reports the same: scalar and NEON, bit for bit, on this machine and on the emulated Cortex-A9.

The newest glibc symbol the unit binary needs is `GLIBC_2.4`. It exports only `clap_entry` and links only `libc`, `libm` and the dynamic linker.

## Where the numbers come from

Documented by the standard or the template it is copied from: the block rules, the note wildcards, the choke of about 20 ms (Kerf uses 64 frames), the TPT state-variable coefficients (`k = 2 − 1.9·resonance`, so the filter does not oscillate on its own), the 10 ms parameter glide, and the screen extension.

Chosen here, and not taken from a particular instrument: one voice, last-note priority with a held-note stack, the 16-frame control period, a 32-bit phase with PolyBLEP on a saw or square edge and PolyBLAMP on a triangle corner, a DC-centered pulse, the per-waveform gains, the one-pole envelope, the squared resonance curve, the drive curve and its cutoff opening, the output ceiling above half scale, the Taylor pitch and cutoff curves, the voice trim of 1.15, filter envelope of ±5 octaves, pressure of 2 octaves, the sub oscillator, oscillator 2's starting phase of 0.37, and the warp modes with their ranges (16 times for sync, 8 times for bend, 5% to 95% for asymmetry, a tenth for squeeze, two cycles for FM, 1/128 to 1/2 for quantize).

The design leaves out wavetables and changes to the audio thread’s floating-point control register.

## Licence

Kerf's code is MIT licensed. The panel uses a small rasterized subset of Inter SemiBold under the SIL Open Font License 1.1. `release-docs/LICENSES.txt` includes its license and the notices for the code, CLAP headers and `sixteen/screen.h`. Maintainers can regenerate the glyphs with `tools/bake-panel-font.cpp` and FreeType and the wordmark and contour lines with `tools/bake-panel-art.cpp` and an SVG-enabled build of Cairo. Neither library is required by the plug-in.
