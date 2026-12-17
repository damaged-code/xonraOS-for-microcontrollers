//TouchTest|1|Touch
// Tap, hold and swipe-left counters for testing the TFT touchscreen.
let taps = 0;
let holds = 0;
let prevs = 0;
let frames = 0;
let draw = function() {
  frames = frames + 1;
  ctext(1, 1, "Touch test");
  text(0, 12, 1, "tap:");
  text(30, 12, 1, str(taps));
  text(64, 12, 1, "hold:");
  text(94, 12, 1, str(holds));
  text(0, 22, 1, "prev (left):");
  text(78, 22, 1, str(prevs));
  text(0, 32, 1, "frames:");
  text(48, 32, 1, str(frames));
  text(0, 42, 1, "ms:");
  text(18, 42, 1, str(ms()));
  ctext(55, 1, "Tap hold swipe");
};
let tap = function() { taps = taps + 1; };
let hold = function() { holds = holds + 1; };
let prev = function() { prevs = prevs + 1; };
