# ChooChooTracker v1.0.28-beta

Changes since **v1.0.27-beta**.

## Multitrack phrases

- Zoom out from the Phrase note column with double OPT to see and edit notes
  across eight tracks side by side. Tracks can have different lengths: their
  ends are shown explicitly. Double OPT zooms back into the selected note.
- Select, copy, paste and transpose notes across tracks without overwriting
  hidden instrument, volume and FX data. Playback markers follow each track;
  aligned rows are structural and may not play at the same time if speeds,
  grooves or jumps differ.
- The usual monitor, screen map and piano remain visible, and the selected
  zoom mode is remembered when navigating between screens.
- Randomize a selection of existing FX values with OPT + RIGHT, respecting
  instrument and command limits. Undo restores the previous values.
- In Classic chains, double-tap a phrase to select the next free phrase ID
  after it.

## Mixer and metering

- Switch between horizontal and vertical mixer views with double OPT. The
  vertical view shows eight stereo track peak meters while retaining track
  controls and access to master EQ, FX and level. The mixer view is saved in
  global settings.
- Peak meters have nonlinear dB scales with more visual resolution near 0 dBFS
  and clearer graduations. Track and master FX and EQ screens show output
  peaks; input meters use the same scale.
- Compressor and limiter inserts show gain reduction; Fatclipper also shows
  clipping attenuation, and OTT displays its individual bands.

## CLAP and controls

- Assign or clear CLAP instrument ADSR parameters, add controls from empty
  rows and keep empty parameter slots in place. Automatable as well as
  modulatable parameters can be used as FX and modulation destinations.
- The CLAP insert parameter picker skips empty and `Blank` placeholders.
  Instrument type navigation can also reach the CLAP screen.
- Map stick directions as controls. Mapping a direction disables analog uses
  of that stick; the other stick continues to work normally.

## Packaging and documentation

- Windows packages now include SDL3.dll when the SDL2 compatibility library
  requires it. Release asset verification checks uploaded filenames and
  digests against the checksums.
- The website now highlights CLAP instruments and effects; project status is
  described as beta.

Back up important projects before upgrading. Projects with empty CLAP
parameter slots require a version that supports sparse CLAP layouts and may
not open in older versions. PS4, Haiku / RenkuOS and
SNDStation builds remain experimental.

**Full changelog:** https://github.com/paiheulevrai/Choochootracker/compare/v1.0.27-beta...v1.0.28-beta
