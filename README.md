# Sample Loop Bench

A waveform editor for turning sustained recordings into playable sampled instruments.

fixtures/reed.wav is an original mono 22050 Hz sustained reed-like note with an attack and release.

## Running

Needs GTK 3, SDL2, a C compiler and pkg-config.

    make run                                  # opens fixtures/reed.wav
    build/sample-loop-bench path/to/note.wav  # any WAV file SDL can read

- Drag the green **start** and orange **end** markers, by the line or the flag, to set the loop.
  A marker lands on the frame under the pointer; hold Shift to pull it to the nearest rising zero
  crossing instead. The loop the window opens with starts and ends on rising crossings.
- Click a marker to select it, then press Left or Right to step it to the neighbouring rising zero
  crossing, or Shift+Left or Shift+Right to move it one frame. Clicking elsewhere deselects.
- Space plays from the first frame, through the attack, and then repeats the loop until Space is
  pressed again.
- Markers can be moved while it plays. The pass that is sounding finishes on the points it began
  with, then the new start and end take over together; the attack is not replayed. Until then the
  green shading and dashed lines stay on the loop being heard, and the status line says the old
  points are still in use.
- The lead-in is drawn blue, the loop green, and the tail that playback never reaches grey. The
  status line says whether playback is still in the attack or which loop pass it is on, and gives
  the loop points and the loop length in frames and milliseconds.
- The seam readout, in 16-bit units, shows the loop's last frame, the first frame it wraps to, and
  the frame the recording had there instead. The step is the difference between those last two:
  what the splice adds on top of the wave's own motion. It is 0 for a join that continues exactly
  as the recording did.
- Each time a marker is dropped, the loop points are printed as `loop_start=N loop_end=N` (frames).
- Ctrl+Q closes the window.

## Tests

    make test

Runs the playback and snapping unit tests, then drives the real window under Xvfb with xdotool and
compares the audio it produces, captured through SDL's disk driver, with the fixture sample for
sample. The window test is skipped when Xvfb or xdotool is missing.
