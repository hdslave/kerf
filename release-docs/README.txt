hdslave Kerf 0.7.0 (development build)
======================================

A monophonic subtractive synthesizer for the SP-16 (CLAP id com.hdslave.kerf).

  Two morphing oscillators, a tunable sub and noise feed a drive stage and
  two selectable filters. Each main oscillator can play a stereo stack.

  PLAY
  Tap an oscillator to cycle its base wave. At 100% Morph, tap to cycle the
  target. Drag the tile to adjust its mix. Push the big knob to switch
  oscillators and turn it to change the waveform. A bright bar marks the
  selected oscillator. Read the front edge of each graph. The thin lines
  behind it repeat the same shape.

  Tap LP, BP, HP or NT for low-pass, band-pass, high-pass or notch. Drag across
  the graph for cutoff and up for resonance. Drag CUT or RES for one axis.
  Drag a point on the amp envelope or its A, D, S or R field to shape the note.
  F ENV controls filter envelope depth. LFO controls pitch depth. LEVEL sets gain.

  EDIT
  Tap a bank or turn the big knob to reach the six controls numbered K1 to K6.
  Kerf asks the host to match that bank on the encoders when you tap it or
  return to the track. Tap the bank again to bring the encoders back. On older
  DriftOS builds, switch to PLAY and back to EDIT to restore the mapping.
  Press the big knob or tap PLAY to return to the performance view. Kerf then
  asks the host for the SOUND encoders, as it does each time it opens on PLAY.

  Drag a value right or up to raise it. To make finer changes, start your drag
  and move off its line until FINE lights up. Travel along the original direction
  now has one eighth the effect. Tap a choice to cycle it or drag to step.

  Pick a section in the top row and a page below it. Each section has six
  pages. Each column sits above two knobs. The left knob in each pair
  drives the upper mint pane. The right knob drives the lower amber pane.
  K1, K3 and K5 run across the top. K2, K4 and K6 run across the bottom.

                  K1  K2             K3  K4             K5  K6
  Sound upper     Osc 1              Osc 2              Detune
  Sound lower     Cutoff             Resonance          Level
  Tuning upper    Osc 2 interval     Osc 2 mix          Detune
  Tuning lower    Sub interval       Sub mix            Tuning

  SOUND
  On OSC 1 and OSC 2, follow each pair from top to bottom.

  K1  Base     Pick saw, square or triangle.
  K2  Target   Tap for sine, triangle, saw or square. Drag to blend them.
  K3  Morph    At 0% you hear Base. At 100% you hear Target.
  K4  Mix      Set the oscillator level.
  K5  Warp     Try Sync for a brighter wave or FM for cross-modulation.
  K6  Amount   Adjust warp depth. Choose Off on K5 to bypass the warp.

  For a sine wave choose Sine on K2, 100% on K3 and Off on K5.
  The other warp choices are Window sync, Bend +/-, Asym +/-, Squeeze
  and Quantize. Watch the picture on K5 as you turn K6.

  SUB + NOISE
  K1 picks a square, sine, triangle, saw or pulse sub. K2 changes the pulse
  width from 12.5% to 50% when Pulse is selected. K3 tunes the sub and K4
  adjusts its level. K5 picks white, pink or band-pass noise. Raise K6 to
  hear the noise.

  UNISON + FILTER
  Start on Square Bass. On Unison 1 choose five voices with K1. K2 sets
  detune, K3 blends in the stack and K4 spreads it in stereo. K5 sets
  starting phase spread and K6 pans. Unison 2 works the same way.
  With Voices Off you have one oscillator. The sub stays single.

  On Filter A, K1 chooses Classic, Ladder 12 or 24, Diode, Comb + or -,
  Formant or Phaser. K2 adds drive. K3 and K4 control cutoff and
  resonance. K5 modulates cutoff with Osc 1. K6 blends the filtered sound in.
  For Classic, choose LP, BP, HP or NT on Mix.

  Filter B adds a second filter with its own cutoff, resonance and drive.
  On K5 choose Serial to run A into B or Parallel to process the same
  input twice. K6 fades from A to B. Tap the model or routing on PLAY
  to jump to the corresponding filter when the expanded header is visible.

  MOD MATRIX
  Mod 1+2 through Mod 7+8 hold two routes each. Pick a source, target and
  signed depth on K1/K3/K5 or K2/K4/K6. Try Env 2, Cutoff and +28%. Tap PICK
  on a target card and tap a highlighted control on any page. You can also
  drag from the page tab onto the control. CANCEL returns without editing.
  Turn K3 or K4 for the full list, including pitch and master pan.

  Env 2 and Env 3 are in Envelopes. Each has delay, attack, hold, decay,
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

  Look for Prism in the host preset list for 12 new sounds. Open Edit,
  then Mod Matrix, then Macros. K1 opens filter A and K2 widens Osc 1.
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
