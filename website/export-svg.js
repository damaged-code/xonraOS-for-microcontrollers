// Paste into the browser console on the page to get an editable SVG copy for Figma.
// Text stays text, blocks stay rectangles, and the device screens become images.
(() => {
  const esc = s => s.replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
  const W = document.documentElement.clientWidth, H = document.documentElement.scrollHeight, sx = scrollX, sy = scrollY, out = [];
  const clear = c => c === 'transparent' || /^rgba.*, 0\)$/.test(c);
  const walk = el => {
    const c = getComputedStyle(el), r = el.getBoundingClientRect(), x = r.left + sx, y = r.top + sy;
    if (c.display === 'none' || c.visibility === 'hidden' || !r.width) return;
    if (el.tagName === 'CANVAS') return void out.push(`<image x="${x}" y="${y}" width="${r.width}" height="${r.height}" href="${el.toDataURL()}"/>`);
    if (el.tagName === 'svg') {
      const v = el.viewBox.baseVal;
      return void out.push(`<g transform="translate(${x} ${y}) scale(${r.width / v.width})">${el.innerHTML}</g>`);
    }
    const b = parseFloat(c.borderLeftWidth) || 0, boxed = b && parseFloat(c.borderRightWidth);
    if (!clear(c.backgroundColor) || boxed) out.push(`<rect x="${x + b / 2}" y="${y + b / 2}" width="${r.width - b}" height="${r.height - b}" rx="${parseFloat(c.borderTopLeftRadius) || 0}" fill="${clear(c.backgroundColor) ? 'none' : c.backgroundColor}"${boxed ? ` stroke="${c.borderLeftColor}" stroke-width="${b}"` : ''}/>`);
    if (!boxed) for (const [w, col, yy] of [[c.borderTopWidth, c.borderTopColor, y], [c.borderBottomWidth, c.borderBottomColor, y + r.height - parseFloat(c.borderBottomWidth)]])
      if (parseFloat(w)) out.push(`<rect x="${x}" y="${yy}" width="${r.width}" height="${parseFloat(w)}" fill="${col}"/>`);
    for (const n of el.childNodes) {
      if (n.nodeType === 1) walk(n);
      if (n.nodeType !== 3 || !n.data.trim()) continue;
      const lines = [], q = document.createRange();
      for (const m of n.data.matchAll(/\S+/g)) {
        q.setStart(n, m.index); q.setEnd(n, m.index + m[0].length);
        const w = q.getClientRects()[0]; if (!w) continue;
        const l = lines[lines.length - 1];
        if (l && Math.abs(l.top - w.top) < 3) l.t += ' ' + m[0]; else lines.push({ t: m[0], left: w.left, top: w.top, h: w.height });
      }
      for (const l of lines) out.push(`<text x="${l.left + sx}" y="${l.top + sy + l.h * .79}" font-family="${esc(c.fontFamily)}" font-size="${parseFloat(c.fontSize)}" font-weight="${c.fontWeight}" font-style="${c.fontStyle}" font-stretch="${c.fontStretch}" letter-spacing="${parseFloat(c.letterSpacing) || 0}" fill="${c.color}">${esc(l.t)}</text>`);
    }
  };
  walk(document.body);
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${W}" height="${H}" viewBox="0 0 ${W} ${H}"><rect width="${W}" height="${H}" fill="#fff"/>${out.join('\n')}</svg>`;
})();
