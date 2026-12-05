# Shift v3 by j5002

Pitch-step sequencer VST3 effect (Windows 64-bit). No knob, pitch only.

A tempo-synced 16-step sequencer sets the transpose per step. Each
bar starts at the middle (0 semitones) and snaps to a whole semitone,
12 up or 12 down (2 octaves, 24 semitones). Drag up/down in a column
to set that step; drag across columns to draw several steps. Turn SEQ
off for no pitch change (dry).

## Glide

Under each step sits a glide knob. Click it to turn glide on or off
for that step (accent = on). Turn it to set the glide time in ms: how
long the pitch takes to glide to the step's interval. Glide off means
the pitch jumps to the step's interval at once.

## Tape stop

Under the grid sits a row of tape-stop buttons, one per step. A lit
step halts the tape: the pitch falls and the sound fades out. Two
knobs set the times, each 50–1500 ms (default 300 ms): STOP is how
long the halt takes, START is how long the restart takes when the
tape comes back on the next plain step.

16 steps, synced to host tempo. RATE sets how long each step lasts:
1/4, 1/8, 1/16 (default) or 1/32 of a note. STEPS sets how many steps
play and show in the grid: 8 or 16 (default). Steps 8-15 stay stored
but inactive in 8-step mode.

Latency: about 23 ms (pitch-shift window). No tail.

## Install

1. Close Studio One.
2. Unzip `shift-v3.zip`.
3. Double-click `Install Shift.bat`.
4. Click Yes on the admin prompt.
5. Open Studio One and rescan plugins.

`Install Shift.bat` removes any old `Shift v*.vst3` from
`C:\Program Files\Common Files\VST3\` and copies the new one there.
If Studio One is open it warns you; it never force-closes anything.

Fallback (only if the .bat fails): copy `Shift v3.vst3` by hand into
`C:\Program Files\Common Files\VST3\`, then rescan in Studio One.
