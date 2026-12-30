# ChooChooTracker v1.0.29-beta

Changes since **v1.0.28-beta**.

## Synthesizers

- Add the EMX-inspired synth engine.
- Add the Bluetribe triple-VCO model to aChChid. Refine oscillator models and
  parameter hints, snap pitch to semitones, and fix filter, waveform and layout
  controls.
- Add the noise-based Bogie Hat2 drum synth and expand its sound controls.

## Dual-screen and navigation

- Add experimental multiple-screen and dual-screen layouts. Keep transport
  aligned with playback and guard editor navigation that is not supported on
  the second display.
- Keep track navigation on the current track and widen VU meters.

## Editing, audio and fixes

- Improve compact phrase editing.
- Add separate per-instrument AMP gain, show track overload on the instrument
  screen, and move AMP between TIC and VOL.
- Import additional WAV formats into the sampler, including floating-point
  audio.
- Fix Simplified Song pattern-clone numbering and index allocation, including
  the exhausted-ID case.
- Add regression coverage for the synths, WAV conversion, track navigation,
  dual-screen playback and pattern cloning; refresh the bundled web build.

Back up projects before upgrading. Projects using new instruments or features
may not work in older versions. PS4, Haiku / RenkuOS and SNDStation remain
experimental.

**Full changelog:** https://github.com/paiheulevrai/Choochootracker/compare/v1.0.28-beta...v1.0.29-beta
