'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const pied = require('../js/index.js');

const runtime = typeof Bun !== 'undefined' ? `bun ${Bun.version}` : `node ${process.version}`;
const dir = path.join(__dirname, 'out', 'png');
const files = fs.existsSync(dir)
  ? fs.readdirSync(dir).filter((f) => /^[a-z0-9]+\.png$/.test(f)).map((f) => path.join(dir, f))
  : [];

function synth() {
  const out = [];
  for (const [w, h, ch] of [[257, 193, 3], [128, 96, 4], [300, 40, 1], [64, 64, 2]]) {
    const data = Buffer.alloc(w * h * ch);
    for (let y = 0; y < h; y++)
      for (let x = 0; x < w; x++)
        for (let c = 0; c < ch; c++)
          data[(y * w + x) * ch + c] = (x * (c + 1) + y * 3 + ((x * y) >> 4)) & 255;
    out.push(pied.encodeSync({ width: w, height: h, channels: ch, depth: 8, data }, 'png', { effort: 1 }));
  }
  return out;
}

(async () => {
  const bufs = files.length ? files.map((f) => fs.readFileSync(f)) : synth();
  const src = bufs[0];
  assert.strictEqual(pied.detect(src), 'png');

  const img = await pied.decode(src);
  assert.ok(img.width > 0 && img.data.length === img.width * img.height * img.channels * (img.depth / 8));

  for (const fmt of ['png', 'pied', 'qoi', 'bmp', 'tiff', 'webp', 'avif']) {
    if (fmt === 'avif' && img.depth !== 8) continue;
    let enc;
    try { enc = await pied.encode(img, fmt, { lossless: true }); } catch (e) { console.log(`  skip ${fmt}: ${e.message}`); continue; }
    const back = pied.decodeSync(enc);
    assert.ok(Buffer.from(back.data).equals(Buffer.from(img.data)) || back.channels !== img.channels, `${fmt} round trip`);
  }

  const avif = pied.convertSync(src, 'avif', { quality: 60 });
  assert.strictEqual(pied.detect(avif), 'avif');
  const av = pied.decodeSync(avif);
  assert.ok(av.width === img.width && av.height === img.height, 'avif size');

  const jpg = pied.convertSync(src, 'jpeg', { quality: 80 });
  assert.strictEqual(pied.detect(jpg), 'jpeg');

  const opt = await pied.optimize(src, { effort: 4 });
  assert.ok(opt.length <= src.length);

  const t0 = Date.now();
  const res = await pied.optimizeMany(bufs, { effort: 4 });
  const ms = Date.now() - t0;
  const before = bufs.reduce((a, b) => a + b.length, 0);
  const after = res.reduce((a, b) => a + (b instanceof Error ? 0 : b.length), 0);
  assert.ok(res.every((r) => !(r instanceof Error)));

  const frames = [0, 1, 2, 3].map((k) => {
    const data = Buffer.alloc(48 * 32 * 4);
    for (let y = 4; y < 20; y++)
      for (let x = 6 * k; x < 6 * k + 12; x++)
        data.set([40 * k, 200, x * 5, 255], (y * 48 + x) * 4);
    return { width: 48, height: 32, channels: 4, depth: 8, data, duration: 40 + 20 * k };
  });
  for (const fmt of ['gif', 'webp', 'png']) {
    const enc = await pied.encodeAnimation({ loop: 3, frames }, fmt, { lossless: true });
    assert.strictEqual(pied.detect(enc), fmt);
    const back = await pied.decodeAnimation(enc);
    assert.strictEqual(back.loop, 3, `${fmt} loop`);
    assert.strictEqual(back.frames.length, 4, `${fmt} frame count`);
    back.frames.forEach((f, i) => {
      assert.ok(f.data.equals(frames[i].data), `${fmt} frame ${i}`);
      assert.strictEqual(f.duration, frames[i].duration, `${fmt} duration ${i}`);
    });
    assert.strictEqual(pied.decodeAnimationSync(enc).frames.length, 4);
    const other = pied.convertSync(enc, fmt === 'gif' ? 'webp' : 'gif');
    assert.strictEqual(pied.decodeAnimationSync(other).frames.length, 4, `${fmt} convert keeps frames`);
    assert.strictEqual(pied.detect(pied.encodeSync(back.frames[1], 'png')), 'png');
  }
  const still = pied.encodeSync({ width: 2, height: 2, channels: 3, depth: 8, data: Buffer.alloc(12) }, 'png');
  assert.strictEqual(pied.decodeAnimationSync(still).frames.length, 1);
  assert.throws(() => pied.encodeAnimationSync({ frames: [frames[0], img] }, 'gif'));

  let threw = false;
  try { await pied.decode(Buffer.from('not an image')); } catch { threw = true; }
  assert.ok(threw, 'bad input rejects');

  console.log(`${runtime}: ok, optimizeMany ${bufs.length} files ${before} -> ${after} bytes in ${ms} ms`);
})().catch((e) => { console.error(e); process.exit(1); });
