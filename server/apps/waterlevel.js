//Water Level|1|Water
// Water level sensor on A0 (S to A0, + to 3V3, - to GND). Reads only while open.
// Tap = alarm on/off (beeps at 80%+). Hold = calibrate: dip to the depth you want as 100%, then hold.
let ready = 0;
let wet = 600;
let avg = 0;
let alarm = 0;
let lastb = 0;
let draw = function() {
  if (ready === 0) {
    let s = load();
    if (s.length > 0) { wet = num(s); }
    if (wet < 50) { wet = 50; }
    avg = knob();
    ready = 1;
  }
  let v = knob();
  avg = div(avg * 3 + v, 4);
  let pct = div(avg * 100, wet);
  if (pct > 100) { pct = 100; }
  text(0, 0, 1, 'Water level');
  ctext(12, 3, str(pct) + '%');
  text(0, 38, 1, 'raw ' + str(avg) + ' full ' + str(wet));
  rect(0, 48, 128, 8, 0);
  rect(2, 50, div(pct * 124, 100), 4, 1);
  let hint = 'Tap alarm Hold cal';
  if (alarm === 1) {
    hint = 'Alarm ON  Hold cal';
    if (pct >= 80) {
      if (ms() - lastb > 400) { beep(1500, 80); lastb = ms(); }
    }
  }
  text(0, 58, 1, hint);
};
let tap = function() { alarm = 1 - alarm; if (alarm === 0) { beep(0, 0); } };
let hold = function() {
  wet = avg;
  if (wet < 50) { wet = 50; }
  save(str(wet));
  beep(1000, 100);
};
