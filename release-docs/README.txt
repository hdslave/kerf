hdslave Kerf 0.6.8
==================

A monophonic subtractive synthesizer for the SP-16 (CLAP id com.hdslave.kerf).

  Two oscillators (saw, square or triangle), a sub, noise, a drive and a resonant
  multimode filter, with an envelope, glide and an LFO.

  PLAY
  Tap an oscillator to cycle its waveform. Drag it to adjust the mix. Push the
  big knob to switch oscillators and turn it to change the marked waveform.

  Tap LP, BP, HP or NT for low-pass, band-pass, high-pass or notch. Drag across
  the graph for cutoff and up for resonance. Drag CUT or RES for one axis.
  Drag a point on the amp envelope or its A, D, S or R field to shape the note.
  F ENV controls filter envelope depth. LFO controls pitch depth. LEVEL sets gain.

  EDIT
  Tap a bank or turn the big knob to reach the six controls numbered K1 to K6.
  Kerf asks the host to match that bank on the encoders when you tap it or
  return to the track. Tap the bank again to bring the encoders back. On older
  DriftOS builds, switch to PLAY and back to EDIT to restore the mapping.
  Press the big knob or tap PLAY to return to the performance view.

  Drag a value right or up to raise it. To make finer changes, start your drag
  and move off its line until FINE lights up. Travel along the original direction
  now has one eighth the effect. Tap a choice to cycle it or drag to step.

  The six encoders follow nine pages. Sound, Mix, Envelope and Motion keep their
  order. Drive puts Curve, Drive, Cutoff, Resonance, Sub and Level together.

  Classic keeps the original response and loads with older projects. Smooth
  rounds off loud peaks and compensates the output gain as Drive increases.
  Listen at matched levels when comparing curves. Both use the same filter opening.

  On the Dynamics page, lower Input trim to soften the sound hitting Drive.
  All four sources move together over 10 ms. Use Level to match output loudness.
  Raise Velocity to cutoff to make soft notes darker. At 3 octaves, half velocity
  lowers cutoff by 1.5 octaves. Full velocity keeps the usual brightness.
  The first six presets and projects saved before 0.3.0 start with both controls at zero.

  Articulation controls the start of each note. Pitch start sets the initial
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

  The Contour page adds three options. All start at their original settings
  when you open a project saved before 0.5.0.

  Filter decay starts at Linked, where Filter env follows the amp envelope.
  Turn it up for an independent sweep from 1 ms to 5 s. A positive Filter env
  gives a bright attack. A negative amount opens the filter as the note rings.
  LFO phase moves the starting point of the modulation. Try 50% to reverse
  the first sweep. Both controls take effect at the next fresh attack.

  Note blend eases the change from a ringing note to the next key. Try 16 or
  32 samples for a smoother line, 8 for a shorter transition, or Off for the
  original response. The first attack from silence stays unchanged.

  Harmony turns a single key into a chord. Raise Osc 2 mix and Sub to hear
  both intervals. Try Osc 2 interval +4 and Sub interval +7 for a major
  chord, or +3 and +7 for minor. Both controls cover -24 to +24 semitones.
  The original settings are 0 and -12. Detune still offsets oscillator 2.

  Equal uses keyboard intervals. Pure tunes both intervals to the root with
  simple ratios. Try zero Detune on a long chord and switch between them.
  Changes apply at the next fresh attack. Use Retrigger for a new chord
  on every step, including overlapping notes. Legato keeps the voicing.

  The seventeen presets include Saw Pad, Square Bass, Keys and Fifth.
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

Installing
----------
Unzip this file at the root of the USB stick you start your host app from with the
boot menu. It adds

  Plugins/Kerf.clap
  PluginDocs/hdslave Kerf-docs/   (this folder)

and nothing else. To remove the plug-in, delete those two.

Then put Kerf on a track, as the host's own documentation says.

Licence
-------
See LICENSES.txt in this folder.
