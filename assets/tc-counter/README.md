# The TC counter

`tc-counter.png` is the display of the TC gauge (`runtime/src/overlay/tc_counter.h`): a ring of light, a rolling wave and the digits 0 to 9, written with a broad pen. It is an original drawing made for this project by Claude, 2026-12-25: no font, nothing taken or traced from a game. The small sign next to the 9, two circles and three points, is drawn by `tools/hud/tc_counter_art.py`.

- One sheet of 64 by 204 points, here with 6 pixels for a point. The places of the pieces are in `tc_counter.h` and in `tools/hud/tc_counter_art.py`.
- After a change: `python -I tools/hud/tc_counter_art.py embed` writes it into the program (`runtime/src/overlay/tc_counter_art.inc`).
- A guest fighter's folder can hold a `tc-counter.png` of its own with the same places. Pictures out of a game stay on the player's PC and never come in here.
