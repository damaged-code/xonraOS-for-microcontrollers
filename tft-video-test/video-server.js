// Streams an animated test "video" as raw RGB565 frames (big-endian) to the ESP8266.
// Run:  node video-server.js     (needs only Node, no packages)
const net = require("net");

const VIDEO_W = 240;  // must match tft-video-test.ino
const VIDEO_H = 160;
const PORT = 8080;
const FRAME_BYTES = VIDEO_W * VIDEO_H * 2;

const SIN = new Float32Array(1024);
for (let i = 0; i < 1024; i++) SIN[i] = Math.sin((i / 1024) * Math.PI * 2);
const sin = (x) => SIN[(Math.floor(x * 162.97) & 1023)];  // x in radians

function hsv565(h) {  // h 0..1 -> RGB565
  const i = Math.floor(h * 6), f = h * 6 - i, q = 1 - f;
  let r, g, b;
  switch (i % 6) {
    case 0: r = 1; g = f; b = 0; break;
    case 1: r = q; g = 1; b = 0; break;
    case 2: r = 0; g = 1; b = f; break;
    case 3: r = 0; g = q; b = 1; break;
    case 4: r = f; g = 0; b = 1; break;
    default: r = 1; g = 0; b = q;
  }
  return ((Math.round(r * 31) << 11) | (Math.round(g * 63) << 5) | Math.round(b * 31));
}
const PALETTE = Array.from({ length: 256 }, (_, i) => hsv565(i / 256));

let touch = null;  // { x, y, at } sent by the board when the screen is touched

function makeFrame(t) {
  const buf = Buffer.allocUnsafe(FRAME_BYTES);
  let o = 0;
  for (let y = 0; y < VIDEO_H; y++) {
    for (let x = 0; x < VIDEO_W; x++) {
      const v = sin(x / 16 + t) + sin(y / 8 - t * 1.3) + sin((x + y) / 16 + t * 0.7) +
        sin(Math.sqrt(x * x + y * y) / 8 - t);
      const c = PALETTE[(Math.floor((v + 4) * 32) + 256) & 255];
      buf[o++] = c >> 8;
      buf[o++] = c & 255;
    }
  }
  // a bouncing white ball so motion is easy to see
  let bx = Math.abs(((t * 70) % (2 * (VIDEO_W - 20))) - (VIDEO_W - 20)) + 10;
  let by = Math.abs(((t * 50) % (2 * (VIDEO_H - 20))) - (VIDEO_H - 20)) + 10;
  if (touch && Date.now() - touch.at < 300) {  // follow the finger while it is down
    bx = touch.x;
    by = touch.y;
  }
  for (let dy = -8; dy <= 8; dy++) {
    for (let dx = -8; dx <= 8; dx++) {
      if (dx * dx + dy * dy > 64) continue;
      const px = Math.floor(bx) + dx, py = Math.floor(by) + dy;
      if (px < 0 || py < 0 || px >= VIDEO_W || py >= VIDEO_H) continue;
      const p = (py * VIDEO_W + px) * 2;
      buf[p] = 0xff;
      buf[p + 1] = 0xff;
    }
  }
  return buf;
}

net.createServer((sock) => {
  let head = "", streaming = false, open = true, rx = "";
  sock.setNoDelay(true);
  sock.on("error", () => {});
  sock.on("close", () => { open = false; if (streaming) console.log("board disconnected"); });
  sock.on("data", (d) => {
    const text = d.toString("latin1");
    if (!streaming) {  // wait for the end of the request header
      head += text;
      if (head.indexOf("\r\n\r\n") < 0) return;
      if (head.indexOf("GET /stream") !== 0) { sock.end("HTTP/1.0 404 Not Found\r\n\r\n"); return; }
      streaming = true;
      console.log("board connected:", sock.remoteAddress);
      sock.write("HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n\r\n");
      start(sock, () => open);
      rx = head.slice(head.indexOf("\r\n\r\n") + 4);
    } else {
      rx += text;
    }
    let n;
    while ((n = rx.indexOf("\n")) >= 0) {  // touch lines from the board: "x,y"
      const m = /^(\d+),(\d+)$/.exec(rx.slice(0, n).trim());
      rx = rx.slice(n + 1);
      if (m) touch = { x: +m[1], y: +m[2], at: Date.now() };
    }
    if (rx.length > 200) rx = "";
  });
}).listen(PORT, "0.0.0.0", () => console.log("video server on port " + PORT));

function start(sock, isOpen) {
  const t0 = Date.now();
  let sent = 0, lastLog = Date.now();
  const next = () => {
    if (!isOpen()) return;
    const t = (Date.now() - t0) / 1000;  // always draw the current moment, so a slow link drops frames
    const ok = sock.write(makeFrame(t));
    sent++;
    if (Date.now() - lastLog > 2000) {
      console.log((sent / ((Date.now() - lastLog) / 1000)).toFixed(1), "frames/s sent");
      sent = 0;
      lastLog = Date.now();
    }
    if (ok) setImmediate(next); else sock.once("drain", next);
  };
  next();
}
