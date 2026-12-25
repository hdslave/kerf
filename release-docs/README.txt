hdslave Kerf 0.7.0 (development build)
======================================

A monophonic subtractive synthesizer for the SP-16 (CLAP id com.hdslave.kerf).

  Two morphing oscillators, a tunable sub and noise feed a drive stage and
  two selectable filters. Each main oscillator can play a stereo stack.

  THE PANEL
  Every setting stands over its knob. The six columns run from left to right
  like K1 to K6 under the screen. Settings that make one shape share a wider
  picture, such as the stages of an envelope or cutoff and resonance.
  A finger in a column turns the knob under it, and the edge of the picture
  lights up. A thin grey line shows a setting that another one holds back,
  such as a warp whose Amount is 0%. It moves with its knob all the same.

  PLAY
  Tap an oscillator to cycle the base wave, or drag to step through them. At
  100% Morph, tap to cycle the target. Push the big knob to switch oscillators
  and turn it to change the waveform. A bright edge marks the selected
  oscillator. Read the front edge of each graph. The lines behind an oscillator
  show its way to the morph target.

  Drag across the filter for cutoff and up for resonance. Tap LP, BP, HP or NT
  for low-pass, band-pass, high-pass or notch. When either filter uses another
  model, the names of filters A and B take their place. Tap one to see that
  filter here and move it. K4 and K5 follow. Drag on Detune or Level to
  change it.

  OSC, FILTER, ENV AND MATRIX
  Tap a view in the top row and a page below it, or turn the big knob to go
  through the pages. Each view has six. Kerf asks the host to match the page
  on the encoders when you tap it or return to the track. Tap the page again
  to bring the encoders back. On older DriftOS builds, switch to PLAY and back
  to restore the mapping. Press the big knob or tap PLAY to return to the
  performance view. Kerf then asks the host for the SOUND encoders, as it does
  each time it opens on PLAY.

  Drag a value right or up to raise it. To make finer changes, start your drag
  and move off its line until FINE lights up. Travel along the original direction
  now has one eighth the effect. Tap a choice to cycle it or drag to step.
  Faders, white dots and round cursors stay under your finger, and wait at
  the end for one that runs past it. In DriftOS, SHIFT + tap on a readout
  resets it to a plain value such as 0, 100% or 1.00 kHz.

          K1        K2         K3       K4       K5         K6
  Sound   Osc 1     Osc 2      Detune   Cutoff   Resonance  Level
  Tuning  Osc 2     Sub        Osc 2    Sub mix  Detune     Tuning
          interval  interval   mix

  OSCILLATORS
  On OSC 1 and OSC 2, read the columns from left to right.

  K1  Base     Pick saw, square or triangle.
  K2  Target   Tap for sine, triangle, saw or square. Drag to blend them.
  K3  Morph    At 0% you hear Base. At 100% you hear Target.
  K4  Mix      Set the oscillator level.
  K5  Warp     Try Sync for a brighter wave or FM for cross-modulation.
  K6  Amount   Adjust warp depth. Choose Off on K5 to bypass the warp.

  For a sine wave choose Sine on K2, 100% on K3 and Off on K5.
  The other warp choices are Window sync, Bend +/-, Asym +/-, Squeeze
  and Quantize. Watch the picture over K5 and K6 as you turn K6.

  SUB + NOISE
  K1 picks a square, sine, triangle, saw or pulse sub. K2 changes the pulse
  width from 12.5% to 50% when Pulse is selected. K3 tunes the sub and K4
  adjusts its level. K5 picks white, pink or band-pass noise. Raise K6 to
  hear the noise.

  UNISON AND FILTERS
  Start on Square Bass. On Unison 1 choose five voices with K1, or tap the
  ladder over it. K2 sets detune and K3 blends in the stack. One finger does
  both on the picture over them. K4 spreads the voices in stereo. K5 sets
  starting phase spread and K6 pans. Unison 2 works the same way.
  With Voices Off you have one oscillator. The sub stays single.

  On Filter A, K1 chooses Classic, Ladder 12 or 24, Diode, Comb + or -,
  Formant or Phaser. K2 adds drive. K3 and K4 control cutoff and
  resonance. K5 modulates cutoff with Osc 1. K6 blends the filtered sound in.
  For Classic, choose LP, BP, HP or NT over the filter or on Mix.

  Filter B adds a second filter with its own cutoff, resonance and drive.
  On K5 choose Serial to run A into B or Parallel to process the same
  input twice. K6 fades from A to B.

  MOD MATRIX
  All eight routes are on the screen. Mod 1+2 through Mod 7+8 put two of them
  on the knobs. K1, K2 and K3 set the source, target and signed depth of the
  left route, and K4, K5 and K6 those of the right one. Try Env 2, Cutoff and
  +28%. Tap PICK. The top row then says PICK A TARGET. Tap a framed setting
  on any page. You can also slide
  from the page's name onto the setting. CANCEL returns without a change.
  Turn K2 or K5 for the full list, including pitch and master pan.

  Env 2 and Env 3 are in Env. Each has delay, attack, hold, decay,
  sustain and release. LFO 2-4 has one waveform and rate pair per LFO.
  Macros offers four assignable sources, a mappable Wheel parameter and
  overall Mod depth. Wheel requires host mapping for a physical controller.
  Depth at zero keeps a route stored and skips its work. Older patches
  start with all extra processing bypassed. For lighter CPU use, start
  with one small stack and add a second filter only when needed.

  DRIVE
  Classic keeps the original response and loads with older projects. Smooth
  rounds off loud peaks and compensates the output gain as Drive increases.
  Listen at matched levels when comparing curves. Both use the same filter opening.

  On the Dynamics page, lower Input trim to soften the sound hitting Drive.
  All four sources move together over 10 ms. Use Level to match output loudness.
  Raise Velocity to cutoff to make soft notes darker. At 3 octaves, half velocity
  lowers cutoff by 1.5 octaves. Full velocity keeps the usual brightness.
  The first six presets and projects saved before 0.3.0 start with both controls at zero.

  The Trigger page shapes the start of each note. Pitch start sets the initial
  offset from -36 to +36 semitones. Pitch decay is the time to fall to 1% of
  that offset. Try +30 for a kick or -7 for a rising lead. Osc 2 phase sets
  where the second oscillator starts in its cycle. These controls take effect
  at the next attack. The original settings are 0 semitones and 37% phase.

  Trigger controls overlapping notes. Auto keeps the original behavior, with a
  new attack when Glide is off and connected notes when Glide is on. Legato
  keeps the envelopes running even with Glide off. Retrigger starts a fresh
  attack on every press and can still slide from the previous pitch.

  Pitch bend and channel pressure follow each note's MIDI channel. Hold a key,
  play another, then release the newer key. The first key returns with its
  own tuning and pressure, including any updates made while you held both.

  The Filter Env page adds three options. All start at their original settings
  when you open a project saved before 0.5.0.

  Filter decay starts at Linked, where Filter env follows the amp envelope.
  Turn it up for an independent sweep from 1 ms to 5 s. A positive Filter env
  gives a bright attack. A negative amount opens the filter as the note rings.
  LFO phase moves the starting point of the modulation. Try 50% to reverse
  the first sweep. Both controls take effect at the next fresh attack.

  Note blend eases the change from a ringing note to the next key. Try 16 or
  32 samples for a smoother line, 8 for a shorter transition, or Off for the
  original response. The first attack from silence stays unchanged.

  Tuning turns a single key into a chord. Raise Osc 2 mix and Sub to hear
  both intervals. Try Osc 2 interval +4 and Sub interval +7 for a major
  chord, or +3 and +7 for minor. Both controls cover -24 to +24 semitones.
  The original settings are 0 and -12. Detune still offsets oscillator 2.

  Equal uses keyboard intervals. Pure tunes both intervals to the root with
  simple ratios. Try zero Detune on a long chord and switch between them.
  Changes apply at the next fresh attack. Use Retrigger for a new chord
  on every step, including overlapping notes. Legato keeps the voicing.

Factory sounds
--------------
  Kerf includes 50 presets. The 19 original sounds keep their keys and
  settings. Each has a Plus version with stereo unison, extra filtering
  and its own modulation. Try Square Bass next to Plus Square Bass.
  Pick the original name when you need the lower processing cost.

  Look for Prism in the host preset list for 12 new sounds. Open Matrix,
  then Macros. K1 opens filter A and K2 widens Osc 1.
  K3 and K4 vary by patch. K5 is Wheel. K6 scales the entire matrix.
  Turn K6 down to hear the underlying tone and back to 100% to restore
  the movement.

  01 Tideglass - Pad. Hold one note for the second swell. Macro 3 adds the
     upper octave and Macro 4 deepens the phaser.
  02 Third Rail - Bass. A narrow diode pulse over a centred sine sub. Play
     short low notes and push Wheel for grit.
  03 Copper Bell - Mallet. An FM strike rings through a positive comb. Play
     around C4. The upper partial shifts with velocity.
  04 Vowel Choir - Voice. Hold notes in the middle octave. An envelope and a
     slow triangle trade two vowel peaks.
  05 Laser Wire - Lead. Slide between notes for a hard sync sweep. Pressure
     brings out vibrato.
  06 Switchyard - Sequence. Hold one note for stepped filter jumps against a
     square-wave gate. Macro 3 accelerates the steps.
  07 Paper Lantern - Pluck. A short noise strike excites a negative comb.
     Random pan moves the upper octave between notes.
  08 Meridian - Strings. Two saw stacks open in opposite directions above a
     pure fifth. Bring in the octave with Wheel.
  09 Vault - Dub stab. A low minor chord hits a driven ladder and a short comb
     in parallel. Macro 3 brings the comb forward.
  10 Liquid Alloy - Reese. Bend two detuned stacks against a steady sub. Macro
     3 raises filter FM and Wheel widens the beating.
  11 Embers - Electric keys. A bright windowed onset fades into a soft
     triangle. Velocity and pressure restore the high branch.
  12 Night Ferry - Drone. Hold a low key. Two envelopes trade colour as a slow
     ramp moves the second filter. Macro 4 adds air.

  The originals include Saw Pad, Square Bass, Keys and Fifth.
  Square Punch keeps the Square Bass patch with less Drive and more attack.
  Smooth Lead uses two saws with the Smooth curve and high Drive.
  Glass Keys adds a quiet saw an octave above a triangle. Try soft and hard hits.
  Touch Bass opens up with velocity over a square, saw and sub.
  Drop Kick falls rapidly into a low triangle. Try MIDI note 36.
  Scoop Lead rises into the first note of each connected phrase.
  Phase Pluck starts two square waves a quarter cycle apart.
  Rubber Bass gives a short bright attack over a sustained bass note.
  Bloom Keys opens the filter over about a second.
  Offbeat starts its beat-synced filter movement half a cycle later.
  Velvet Major plays a sustained major triad from one key.
  Minor Stab pairs a minor triad with a short filter sweep.
  Deep Fifth puts the sub two octaves below the root. Try MIDI note 57.

  Umber Saw and Flare Saw Alt offer two more saw bass voicings.

Installing
----------
Unzip this file on your computer. On the USB stick you start your host app from, open
the Plugins folder (make it at the root of the stick if there is none) and drag these
two into it:

  Kerf.clap
  Kerf   (a folder: this file is in its docs folder)

If the computer asks, replace the older copies of these two. Eject the stick before you
pull it out.

Older releases kept this file in PluginDocs/hdslave Kerf-docs on the stick. You can
delete that folder. To remove the plug-in, delete Kerf.clap and the Kerf folder.

Then put Kerf on a track, as the host's own documentation says.

Licence
-------
See LICENSES.txt in this folder.
