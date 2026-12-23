// Browser copy of the xonraOS screen, used on the product page. Layout, icons, colours and the
// 128x64 one-bit picture follow firmware/xonraOS (xonraOS.ino and tft_display.h).
'use strict';
const XOS = (() => {
  // Adafruit GFX 5x7 font, characters 32..126, 5 column bytes each
  const FONT = '000000000000005F00000007000700147F147F14242A7F2A12231308646236495620500008070300001C2241000041221C002A1C7F1C2A08083E080800807030000808080808000060600020100804023E5149453E00427F400072494949462141494D331814127F1027454545393C4A49493141211109073649494936464949291E0000140000004034000000081422411414141414004122140802015909063E415D594E7C1211127C7F494949363E414141227F4141413E7F494949417F090909013E414151737F0808087F00417F41002040413F017F081422417F404040407F021C027F7F0408107F3E4141413E7F090909063E4151215E7F09192946264949493203017F01033F4040403F1F2040201F3F4038403F631408146303047804036159494D43007F4141410204081020004141417F04020102044040404040000307080020545478407F284444383844444428384444287F385454541800087E090218A4A49C787F0804047800447D40002040403D007F1028440000417F40007C047804787C080404783844444438FC1824241818242418FC7C08040408485454542404043F44243C4040207C1C2040201C3C4030403C44281028444C9090907C4464544C440008364100000077000000413608000201020402';

  const c565 = c => `rgb(${(c >> 11) * 255 / 31 | 0},${(c >> 5 & 63) * 255 / 63 | 0},${(c & 31) * 255 / 31 | 0})`;
  const NAMES = ['Mono', 'Cyan', 'Green', 'Amber', 'Pink', 'Blue', 'Mint', 'Ocean', 'Sunset', 'Violet',
    'Gold', 'Coral', 'Ice', 'Lime', 'Lavender', 'Fuchsia', 'Ruby', 'Peach', 'Neon', 'Steel'];
  const FG = [0xFFFF, 0x07FF, 0x07E0, 0xFD20, 0xF81F, 0x5D9F, 0x8FF8, 0x6E9F, 0xFCEC, 0xC3FF, 0xFE8C, 0xFBED, 0xBF5F, 0xB7EB, 0xD5FF, 0xFAFC, 0xFA6D, 0xFE14, 0x3FE2, 0xCEBC];
  const BG = [0x0000, 0x000F, 0x0200, 0x2100, 0x2008, 0x0010, 0x00C2, 0x08C5, 0x2861, 0x1845, 0x18C0, 0x2842, 0x08A4, 0x1101, 0x1065, 0x2044, 0x2822, 0x28A2, 0x0040, 0x08A3];
  const AC = [0xFFFF, 0xFFE0, 0xB7EB, 0xFFE0, 0xD5FF, 0x07FF, 0xFFE0, 0xFFFF, 0xF81F, 0xFFE0, 0xFFFF, 0xFFE0, 0xFFFF, 0xFFFF, 0xFFE0, 0x07FF, 0xFFE0, 0xFFFF, 0x07FF, 0xFFE0];
  const THEMES = NAMES.map((name, i) => ({ name, fg: c565(FG[i]), bg: c565(BG[i]), ac: c565(AC[i]) }));
  const pal = (f, b, a) => ({ fg: c565(f), bg: c565(b), ac: c565(a) });
  const STORE = pal(0xFD20, 0x2100, 0xFFE0), GAME = pal(0x07E0, 0x0200, 0x07FF), SETUP = pal(0x07FF, 0x000F, 0xFFE0);

  // One-bit 128x64 picture
  function Pic() {
    const b = new Uint8Array(128 * 64);
    const p = {
      clear() { b.fill(0); },
      rect(x, y, w, h, v = 1) {
        for (let j = Math.max(0, y | 0); j < Math.min(64, (y | 0) + h); j++)
          for (let i = Math.max(0, x | 0); i < Math.min(128, (x | 0) + w); i++) b[j * 128 + i] = v;
      },
      frame(x, y, w, h) { p.rect(x, y, w, 1); p.rect(x, y + h - 1, w, 1); p.rect(x, y, 1, h); p.rect(x + w - 1, y, 1, h); },
      text(x, y, size, s, v = 1) {
        for (const ch of String(s)) {
          const k = (ch.charCodeAt(0) - 32) * 10;
          if (k >= 0 && k < FONT.length) for (let c = 0; c < 5; c++) {
            const bits = parseInt(FONT.substr(k + c * 2, 2), 16);
            for (let r = 0; r < 8; r++) if (bits >> r & 1) p.rect(x + c * size, y + r * size, size, size, v);
          }
          x += 6 * size;
        }
      },
      ctext(y, size, s, v = 1) { p.text((128 - String(s).length * 6 * size) >> 1, y, size, s, v); },
      // 2.5x across and 3.5x down, title rows in the accent colour, like TftDisplay::display()
      paint(g, t, acc) {
        g.fillStyle = t.bg; g.fillRect(0, 0, 320, 224);
        for (let y = 0; y < 64; y++) for (let x = 0; x < 128; x++) {
          if (!b[y * 128 + x]) continue;
          const hot = y < 9 || (acc && x >= acc[0] && y >= acc[1] && x < acc[0] + acc[2] && y < acc[1] + acc[3]);
          let n = x + 1;
          while (n < 128 && b[y * 128 + n] && !acc) n++;
          g.fillStyle = hot ? t.ac : t.fg;
          const x0 = (x * 5) >> 1, y0 = (y * 7) >> 1;
          g.fillRect(x0, y0, ((n * 5) >> 1) - x0, (((y + 1) * 7) >> 1) - y0);
          x = n - 1;
        }
      }
    };
    return p;
  }

  const band = g => {
    g.fillStyle = '#000'; g.fillRect(0, 224, 320, 16);
    g.fillStyle = '#7b7d7b'; g.beginPath(); g.roundRect(140, 230, 40, 4, 2); g.fill();
  };

  const two = n => String(n).padStart(2, '0');
  function clock(p) {
    const d = new Date(), h = d.getHours() % 12 || 12;
    p.ctext(0, 1, 'Clock');
    p.ctext(16, 4, h + ':' + two(d.getMinutes()));
    p.ctext(49, 1, d.toLocaleDateString('en-GB', { weekday: 'short', day: 'numeric', month: 'short' }).replace(',', '') + (d.getHours() < 12 ? '  AM' : '  PM'));
    p.rect(0, 61, Math.round((d.getSeconds() + d.getMilliseconds() / 1000) / 60 * 128), 3);
  }

  // The same functions Store apps get on the board
  function runApp(code, p) {
    let saved = '';
    const api = {
      text: (x, y, s, t) => p.text(x, y, s, t), ctext: (y, s, t) => p.ctext(y, s, t), rect: (x, y, w, h, f) => f ? p.rect(x, y, w, h) : p.frame(x, y, w, h),
      str: n => String(n), num: s => parseInt(s, 10) || 0, load: () => saved, save: s => { saved = s; },
      div: (a, b) => Math.trunc(a / b), mod: (a, b) => a % b, ms: () => performance.now() | 0, beep() {}
    };
    const keys = Object.keys(api);
    return new Function(...keys, code + '\nreturn {draw, tap, hold, prev};')(...keys.map(k => api[k]));
  }

  // ---------- Home screen ----------
  const TILES = [[17, 48], [122, 48], [227, 48], [17, 168], [122, 168], [227, 168]];
  function icon(g, i, x, y) {
    const cx = x + 35, cy = y + 35;
    const dot = (a, b, r, c) => { g.fillStyle = c; g.beginPath(); g.arc(a, b, r, 0, 7); g.fill(); };
    const box = (a, b, w, h, r, c) => { g.fillStyle = c; g.beginPath(); g.roundRect(a, b, w, h, r); g.fill(); };
    const ln = (a, b, c, d, w) => { g.strokeStyle = '#000'; g.lineWidth = w; g.lineCap = 'round'; g.beginPath(); g.moveTo(a, b); g.lineTo(c, d); g.stroke(); };
    const tri = pts => { g.fillStyle = '#fff'; g.beginPath(); pts.forEach(q => g.lineTo(...q)); g.fill(); };
    if (i === 0) { dot(cx, cy, 19, '#000'); dot(cx, cy, 15, '#fff'); ln(cx, cy - 9, cx, cy, 4); ln(cx, cy, cx + 9, cy + 5, 4); }
    if (i === 1) { box(cx - 20, cy - 11, 40, 23, 8, '#000'); box(cx - 14, cy - 2, 12, 4, 0, '#fff'); box(cx - 10, cy - 6, 4, 12, 0, '#fff'); dot(cx + 9, cy - 4, 3, '#fff'); dot(cx + 15, cy + 4, 3, '#fff'); }
    if (i === 2) {
      for (const [a, b] of [[0, 4], [1, 4], [2, 4], [3, 4], [3, 3], [3, 2], [4, 2], [5, 2]]) box(cx - 21 + a * 7, cy - 21 + b * 7, 7, 7, 1, '#000');
      dot(cx - 11, cy - 11, 3, '#000'); box(cx + 17, cy - 5, 2, 2, 0, '#fff');
    }
    if (i === 3) { box(cx - 16, cy - 4, 32, 23, 5, '#000'); box(cx - 12, cy, 24, 15, 3, '#fff'); g.strokeStyle = '#000'; g.lineWidth = 3; g.beginPath(); g.arc(cx, cy - 4, 9, Math.PI, 0); g.stroke(); }
    if (i === 4) { for (let k = 0; k < 8; k++) { const a = k * Math.PI / 4; ln(cx + Math.cos(a) * 13, cy + Math.sin(a) * 13, cx + Math.cos(a) * 17, cy + Math.sin(a) * 17, 5); } dot(cx, cy, 14, '#000'); dot(cx, cy, 6, '#fff'); }
    if (i === 5) { box(x + 8, y + 13, 55, 45, 7, '#000'); dot(x + 25, y + 27, 5, '#fff'); tri([[x + 11, y + 53], [x + 20, y + 42], [x + 26, y + 53]]); tri([[x + 27, y + 53], [x + 44, y + 35], [x + 60, y + 53]]); }
  }
  function home(g, press) {
    const sky = g.createLinearGradient(0, 0, 0, 26);
    sky.addColorStop(0, '#0044ff'); sky.addColorStop(1, '#000');
    const low = g.createLinearGradient(0, 26, 0, 240);
    low.addColorStop(0, '#000'); low.addColorStop(1, '#0e0e0e');
    g.fillStyle = low; g.fillRect(0, 0, 320, 240); g.fillStyle = sky; g.fillRect(0, 0, 320, 26);
    g.strokeStyle = g.fillStyle = '#fff'; g.lineCap = 'round'; g.lineWidth = 2;
    g.beginPath(); g.arc(19, 18, 8, -64.6 * Math.PI / 180, 244.6 * Math.PI / 180); g.stroke();
    g.beginPath(); g.moveTo(19, 8); g.lineTo(19, 17); g.stroke();
    g.beginPath(); g.arc(300.5, 25, 2.2, 0, 7); g.fill();
    for (const r of [8, 13, 18]) { g.globalAlpha = r > 15 ? .41 : 1; g.beginPath(); g.arc(300.5, 27.4, r, -.75 * Math.PI, -.25 * Math.PI); g.stroke(); }
    g.globalAlpha = 1;
    g.textAlign = 'center'; g.font = '12.5px Arial, Helvetica, sans-serif';
    TILES.forEach(([x, y], i) => {
      g.fillStyle = press === i ? '#9db8ff' : '#fff';
      g.beginPath(); g.roundRect(x, y, 71, 71, 5); g.fill();
      icon(g, i, x, y);
      if (y < 100) { g.fillStyle = '#fff'; g.fillText(['Clock', 'Jump', 'Snake'][i], x + 35.5, y + 87); }
    });
    g.fillStyle = '#6d6d6d'; g.fillRect(317, 43, 3, 136);
  }

  // ---------- The whole device ----------
  function device(canvas, opt) {
    const g = canvas.getContext('2d'), p = Pic(), still = matchMedia('(prefers-reduced-motion: reduce)').matches;
    canvas.width = 960; canvas.height = 720;
    const logo = new Image(); logo.src = 'logo.png';
    const S = { app: still ? 'home' : 'boot', t0: performance.now(), theme: 5, press: -1, cat: -1, row: 0 };
    const user = runApp(opt.app, p);
    let J, N, seen = true;

    const go = a => {
      S.app = a; S.t0 = performance.now(); S.cat = -1;
      if (a === 'jump') J = { h: 0, v: 0, x: 140, score: 0, over: false };
      if (a === 'snake') N = { b: [[8, 6], [7, 6], [6, 6]], d: 0, f: [20, 6], last: 0, over: false, score: 0 };
      if (opt.onApp) opt.onApp(a);
      draw();
    };

    const boot = t => {
      g.fillStyle = '#000'; g.fillRect(0, 0, 320, 240);
      for (const top of [1, 0]) {
        const a = .82 + .18 * Math.sin(t / 380 + top), s = g.createLinearGradient(0, top ? 0 : 240, 0, top ? 44 : 196);
        s.addColorStop(0, `rgba(30,120,255,${a})`); s.addColorStop(.45, `rgba(8,40,130,${a * .6})`); s.addColorStop(1, 'rgba(0,0,0,0)');
        g.fillStyle = s; g.fillRect(0, top ? 0 : 196, 320, 44);
      }
      g.globalAlpha = Math.min(1, t / 400);
      if (logo.complete && logo.naturalWidth) g.drawImage(logo, 98, 42);
      g.fillStyle = '#c6c3c6'; g.textAlign = 'center'; g.font = 'italic 800 26px Archivo, Arial, sans-serif'; g.fillText('xonraos', 160, 190);
      g.globalAlpha = 1;
      if (t > 2500) go('home');
    };

    const screens = {
      clock() { clock(p); return [THEMES[S.theme], [0, 60, 128, 4]]; },
      jump() {
        if (!J.over) {
          J.h = Math.max(0, J.h + J.v); J.v = J.h > 0 ? J.v - .55 : 0; J.x -= 2.6 + J.score * .08;
          if (J.x < -8) { J.x = 128 + Math.random() * 40; J.score++; }
          if (J.x < 25 && J.x + 6 > 16 && J.h < 10) J.over = true;
        }
        p.text(0, 0, 1, 'Jump'); p.text(98, 0, 1, String(J.score).padStart(5));
        p.rect(0, 58, 128, 1); p.rect(16, 50 - J.h, 8, 8); p.rect(J.x, 48, 6, 10);
        if (J.over) { p.ctext(18, 2, 'Game over'); p.ctext(37, 1, 'Tap to retry'); }
        return [GAME];
      },
      snake(now) {
        if (!N.over && now - N.last > 150) {
          N.last = now;
          const [dx, dy] = [[1, 0], [0, 1], [-1, 0], [0, -1]][N.d], h = [(N.b[0][0] + dx + 32) % 32, (N.b[0][1] + dy + 13) % 13];
          if (N.b.some(c => c[0] === h[0] && c[1] === h[1])) N.over = true;
          N.b.unshift(h);
          if (h[0] === N.f[0] && h[1] === N.f[1]) { N.score++; N.f = [Math.random() * 32 | 0, Math.random() * 13 | 0]; } else N.b.pop();
        }
        p.text(0, 0, 1, 'Snake'); p.text(98, 0, 1, String(N.score).padStart(5));
        for (const [x, y] of N.b) p.rect(x * 4, 12 + y * 4, 4, 4);
        p.frame(N.f[0] * 4, 12 + N.f[1] * 4, 4, 4);
        if (N.over) { p.rect(8, 22, 112, 28, 0); p.ctext(24, 2, 'Game over'); p.ctext(42, 1, 'Tap to retry'); }
        return [GAME];
      },
      store() {
        const cats = Object.keys(opt.store);
        if (S.cat < 0) {
          p.ctext(0, 1, 'Store');
          cats.forEach((c, i) => { const x = i % 2 * 64 + 2, y = 12 + (i >> 1) * 26; p.frame(x, y, 60, 23); p.text(x + ((60 - c.length * 6) >> 1), y + 8, 1, c); });
          return [STORE];
        }
        p.ctext(0, 1, cats[S.cat]);
        opt.store[cats[S.cat]].slice(0, 5).forEach((a, i) => p.text(6, 13 + i * 10, 1, a[0]));
        return [STORE];
      },
      settings() {
        const rows = [['Time format', '12h'], ['Brightness', 'High'], ['Sound', 'On'], ['Wi-Fi setup', '>'], ['Theme', THEMES[S.theme].name]];
        p.ctext(0, 1, 'Settings');
        rows.forEach(([a, b], i) => { const y = 12 + i * 10, on = i === S.row; if (on) p.rect(0, y - 1, 128, 10); p.text(3, y, 1, a, on ? 0 : 1); p.text(125 - b.length * 6, y, 1, b, on ? 0 : 1); });
        return [SETUP, [0, 11 + S.row * 10, 128, 10]];
      },
      count() { user.draw(); return [THEMES[S.theme]]; }
    };

    function draw() {
      const now = performance.now();
      g.setTransform(3, 0, 0, 3, 0, 0);
      if (S.app === 'boot') return boot(now - S.t0);
      if (S.app === 'home') return home(g, S.press);
      p.clear();
      const [t, acc] = screens[S.app](now);
      p.paint(g, t, acc); band(g);
    }

    function tap(x, y) {  // screen pixels, 320 x 240
      if (S.app === 'boot') return go('home');
      if (S.app === 'home') {
        const i = TILES.findIndex(([a, b]) => x >= a && x < a + 71 && y >= b && y < b + 80);
        if (i >= 0) { S.press = i; draw(); setTimeout(() => { S.press = -1; go(['clock', 'jump', 'snake', 'store', 'settings', 'count'][i]); }, 90); }
        return;
      }
      if (y >= 224) return go('home');
      const oy = y / 3.5, ox = x / 2.5;
      if (S.app === 'jump') { if (J.over) go('jump'); else if (J.h === 0) { J.v = 4.4; J.h = .1; } }
      if (S.app === 'snake') { if (N.over) go('snake'); else N.d = (N.d + 1) % 4; }
      if (S.app === 'store') { S.cat = S.cat < 0 && oy > 11 ? (ox > 64 ? 1 : 0) + (oy > 37 ? 2 : 0) : -1; }
      if (S.app === 'settings') { const r = Math.floor((oy - 11) / 10); if (r >= 0 && r < 5) { S.row = r; if (r === 4) setTheme((S.theme + 1) % 20); } }
      if (S.app === 'count') user.tap();
      draw();
    }
    function setTheme(i) { S.theme = i; if (opt.onTheme) opt.onTheme(i); draw(); }

    canvas.addEventListener('click', e => { const r = canvas.getBoundingClientRect(); tap((e.clientX - r.left) / r.width * 320, (e.clientY - r.top) / r.height * 240); });
    canvas.addEventListener('keydown', e => {
      const n = '123456'.indexOf(e.key);
      if (n >= 0) go(['clock', 'jump', 'snake', 'store', 'settings', 'count'][n]);
      else if (e.key === 'Escape') go('home');
      else if (e.key === ' ' || e.key === 'Enter') tap(160, 120);
      else return;
      e.preventDefault();
    });
    new IntersectionObserver(es => { seen = es[0].isIntersecting; }).observe(canvas);
    logo.onload = draw;
    draw();
    setInterval(() => { if (seen && !document.hidden && S.app !== 'home') draw(); }, 40);
    return { go, setTheme };
  }

  // A single small screen (theme preview, app example)
  function mini(canvas, paintInto, theme) {
    const g = canvas.getContext('2d'), p = Pic();
    canvas.width = 960; canvas.height = 672;
    const draw = () => { g.setTransform(3, 0, 0, 3, 0, 0); p.clear(); const acc = paintInto(p); p.paint(g, theme(), acc); };
    return { draw, pic: p };
  }

  return { THEMES, device, mini, clock, runApp };
})();
