'use strict';
const assert = require('assert');
const pied = require('../js/index.js');
const sharp = require('../js/sharp.js');

const runtime = typeof Bun !== 'undefined' ? `bun ${Bun.version}` : `node ${process.version}`;

function photo(width, height, channels = 3) {
  const data = Buffer.alloc(width * height * channels, 255);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++)
      for (let c = 0; c < Math.min(channels, 3); c++)
        data[(y * width + x) * channels + c] =
          [(x * 255) / width, (y * 255) / height, 128 + 90 * Math.sin((x + y) / 9)][c];
  return { width, height, channels, depth: 8, data };
}

const at = (img, x, y) => [...img.data.subarray((y * img.width + x) * img.channels).subarray(0, 3)];
const near = (a, b, tol, what) =>
  assert.ok(a.every((v, i) => Math.abs(v - b[i]) <= tol), `${what}: ${a} is not near ${b}`);

/* splices an EXIF orientation segment in after the start marker */
function oriented(jpeg, value) {
  const exif = Buffer.from('ffe1002245786966000049492a0008000000010012010300010000000000000000000000', 'hex');
  exif[28] = value;
  return Buffer.concat([jpeg.subarray(0, 2), exif, jpeg.subarray(2)]);
}

const svg = (body, size = 'width="40" height="20"') =>
  Buffer.from(`<svg xmlns="http://www.w3.org/2000/svg" ${size}>${body}</svg>`);

const tests = {
  async sizes() {
    const src = photo(300, 200);
    const size = async (o) => {
      const r = await pied.render(src, o);
      return `${r.width}x${r.height}`;
    };
    assert.equal(await size({ width: 100 }), '100x67');
    assert.equal(await size({ width: 100, height: 100 }), '100x100');
    assert.equal(await size({ width: 100, height: 100, fit: 'inside' }), '100x67');
    assert.equal(await size({ width: 100, height: 100, fit: 'outside' }), '150x100');
    assert.equal(await size({ width: 100, height: 100, fit: 'contain' }), '100x100');
    assert.equal(await size({ width: 90, height: 80, fit: 'fill' }), '90x80');
    assert.equal(await size({ width: 900, fit: 'inside', withoutEnlargement: true }), '300x200');
    assert.equal(await size({ crop: { x: 5, y: 5, width: 60, height: 40 }, width: 30 }), '30x20');
  },

  async pixels() {
    const src = photo(300, 200);
    const small = await pied.render(src, { width: 150, height: 100, fit: 'fill' });
    near(at(small, 75, 50).slice(0, 2), [128, 128], 3, 'middle keeps its color');
    const west = await pied.render(src, { width: 50, height: 200, gravity: 'west' });
    const east = await pied.render(src, { width: 50, height: 200, gravity: 'east' });
    assert.ok(at(west, 25, 100)[0] < 30 && at(east, 25, 100)[0] > 225);
    const flat = { width: 9, height: 9, channels: 4, depth: 8, data: Buffer.alloc(324) };
    for (let i = 0; i < 81; i++) flat.data.set(i % 9 < 4 ? [255, 0, 0, 255] : [0, 0, 255, 0], i * 4);
    const cut = await pied.render(flat, { width: 5, height: 5, fit: 'fill' });
    for (let i = 0; i < 25; i++)
      if (cut.data[i * 4 + 3]) assert.ok(cut.data[i * 4 + 2] < 3, 'clear pixels do not bleed');
  },

  async orientation() {
    const jpeg = pied.encodeSync(photo(120, 80), 'jpeg', { quality: 95 });
    const upright = await pied.render(jpeg, { width: 60 });
    /* where the stored top-left corner ends up for each orientation */
    const corner = [, [0, 0], [1, 0], [1, 1], [0, 1], [0, 0], [1, 0], [1, 1], [0, 1]];
    for (let o = 1; o <= 8; o++) {
      const file = oriented(jpeg, o);
      assert.equal(pied.probe(file).orientation, o);
      const img = await pied.render(file, { width: o < 5 ? 60 : 40 });
      assert.deepEqual([img.width, img.height], o < 5 ? [60, 40] : [40, 60]);
      const [cx, cy] = corner[o];
      near(at(img, cx * (img.width - 1), cy * (img.height - 1)), at(upright, 0, 0), 6, `orientation ${o}`);
      const raw = await pied.render(file, { width: 60, autoOrient: false });
      assert.deepEqual([raw.width, raw.height], [60, 40]);
    }
  },

  async overlays() {
    const black = { width: 200, height: 100, channels: 3, depth: 8, data: Buffer.alloc(60000) };
    const mark = svg('<rect width="40" height="20" fill="#fff"/>');
    const se = await pied.render(black, { overlays: [{ input: mark, gravity: 'southeast', opacity: 0.5 }] });
    near(at(se, 190, 90), [128, 128, 128], 1, 'half opacity');
    near(at(se, 150, 90), [0, 0, 0], 0, 'outside the mark');
    const placed = await pied.render(black, { overlays: [{ input: mark, left: -20, top: 0 }] });
    near(at(placed, 10, 10), [255, 255, 255], 0, 'clipped at the left');
    near(at(placed, 25, 10), [0, 0, 0], 0, 'past the clipped mark');
    const turned = await pied.render(black, {
      overlays: [{ input: mark, at: [{ x: 50, y: 50 }, { x: 150, y: 50 }], width: 40, height: 10, rotate: 90 }],
    });
    for (const x of [50, 150]) {
      near(at(turned, x, 35), [255, 255, 255], 0, 'turned mark is tall');
      near(at(turned, x + 12, 50), [0, 0, 0], 0, 'turned mark is thin');
    }
    await assert.rejects(pied.render(black, { overlays: [{ input: Buffer.from('nope') }] }));
  },

  async svg() {
    const img = await pied.render(svg('<g transform="translate(20 0)"><circle cx="10" cy="10" r="8" fill="#08f"/></g>'));
    assert.deepEqual([img.width, img.height, img.channels], [40, 20, 4]);
    near(at(img, 30, 10), [0, 136, 255], 0, 'circle');
    assert.equal(img.data[(10 * 40 + 5) * 4 + 3], 0);
    const big = await pied.render(svg('<path d="M0 0h40v20z" fill="red"/>'), { width: 400 });
    assert.equal(big.width, 400);
    assert.equal(pied.probe(svg('', 'viewBox="0 0 30 10"')).width, 30);
    let bomb = '<g id="a0"><path d="M0 0h9v9z"/></g>';
    for (let i = 1; i < 20; i++) bomb += `<g id="a${i}">${`<use href="#a${i - 1}"/>`.repeat(10)}</g>`;
    await assert.rejects(pied.render(svg(bomb)), /limits/);
    assert.equal((await pied.render(svg('<image href="file:///etc/passwd" width="9" height="9"/>'))).data.some(Boolean), false);
    const layers = '<g opacity=".5"><path d="M0 0h9v9z"/></g>'.repeat(3000);
    await assert.rejects(pied.render(svg(layers, 'width="4000" height="4000"')), /limits/);
  },

  async badInput() {
    const jpeg = pied.encodeSync(photo(256, 256), 'jpeg');
    const cut = jpeg.subarray(0, jpeg.length / 2);
    await assert.rejects(pied.render(cut), /truncated/);
    assert.equal((await pied.render(cut, { strict: false })).width, 256);
    await assert.rejects(pied.render(jpeg, { maxPixels: 100 }), /limits/);
    await assert.rejects(pied.render(jpeg, { width: 0.5 }), RangeError);
    await assert.rejects(pied.render(jpeg, { fit: 'squash' }), TypeError);
    await assert.rejects(pied.render(jpeg, { format: 'heic' }), TypeError);
    assert.throws(() => pied.probe(Buffer.from('nope')), /unsupported/);
  },

  async palettePng() {
    const soft = photo(200, 150, 4);
    for (let i = 0; i < 30000; i++) soft.data[i * 4 + 3] = (i % 200) + 28;
    for (const [src, palette] of [[photo(200, 150), 256], [soft, 64]]) {
      const png = (await pied.render(src, { format: 'png', palette })).data;
      const back = await pied.render(png, { alpha: 'add' });
      const colors = new Set();
      let off = 0;
      for (let i = 0; i < 30000; i++) {
        colors.add(back.data.readUInt32LE(i * 4));
        off += Math.abs(back.data[i * 4] - src.data[i * src.channels]) / 30000;
      }
      assert.ok(colors.size <= palette, `${colors.size} colors`);
      assert.ok(off < (palette === 256 ? 8 : 24), `red is off by ${off}`);
    }
  },

  /* sharp's own call shapes and defaults */
  async sharpApi() {
    const jpeg = await sharp({ create: { width: 320, height: 200, channels: 3, background: '#334455' } }).jpeg().toBuffer();
    const meta = await sharp(jpeg).metadata();
    assert.deepEqual([meta.format, meta.width, meta.height, meta.size, meta.hasAlpha, meta.pages],
      ['jpeg', 320, 200, jpeg.length, false, undefined]);

    const { data, info } = await sharp(jpeg).rotate().removeAlpha()
      .resize(224, 224, { fit: 'cover', kernel: 'cubic' }).raw().toBuffer({ resolveWithObject: true });
    assert.equal(data.length, 224 * 224 * 3);
    assert.deepEqual([info.width, info.height, info.channels], [224, 224, 3]);
    near([...data.subarray(0, 3)], [0x33, 0x44, 0x55], 2, 'created color');

    const frame = sharp(data, { raw: { width: 224, height: 224, channels: 3 } })
      .composite([{ input: svg('<rect width="40" height="20" fill="#f00"/>'), top: 0, left: 0 }]);
    for (const [format, options] of Object.entries({
      jpeg: { quality: 82, mozjpeg: true, progressive: true },
      png: { quality: 82, compressionLevel: 9, adaptiveFiltering: true },
      webp: { quality: 77, lossless: false, nearLossless: false, effort: 4 },
      avif: { quality: 74, lossless: false, chromaSubsampling: '4:2:0', effort: 2 },
      tiff: { quality: 82, compression: 'lzw' },
      gif: {},
    })) {
      const out = await frame.clone().toFormat(format, options).toBuffer({ resolveWithObject: true });
      assert.equal(pied.detect(out.data), format);
      assert.equal(out.info.width, 224);
      near(at(await pied.render(out.data), 10, 10), [255, 0, 0], 12, `${format} overlay`);
    }

    const crop = await sharp(jpeg).extract({ left: 10, top: 10, width: 50, height: 40 }).toBuffer({ resolveWithObject: true });
    assert.deepEqual([crop.info.width, crop.info.height, crop.info.format], [50, 40, 'jpeg']);
    const gray = pied.encodeSync({ width: 8, height: 8, channels: 1, depth: 8, data: Buffer.alloc(64, 90) }, 'jpeg');
    assert.equal((await sharp(gray).raw().toBuffer()).length, 192);
    assert.throws(() => sharp(jpeg).rotate(45), /not supported/);
    assert.throws(() => sharp(jpeg).composite([{ input: jpeg, blend: 'multiply' }]), /not supported/);
    await assert.rejects(sharp(Buffer.from('nope')).metadata(), /unsupported image format/);
  },

  async text() {
    let img;
    try {
      img = await pied.drawText({ text: 'Ọlọ́run Studio', size: 80 });
    } catch (e) {
      if (!/usable font/.test(e.message)) throw e;
      return console.log('  text: skipped, no system font');
    }
    assert.ok(img.width > 300 && img.height > 60 && img.channels === 4);
    const mark = await sharp({
      text: { text: '<span foreground="#ff0000">A &amp; B</span>', font: 'sans-serif bold', rgba: true, dpi: 600 },
    }).png().toBuffer({ resolveWithObject: true });
    assert.ok(mark.info.width > mark.info.height);
    const px = await pied.decode(mark.data);
    const solid = px.data.findIndex((v, i) => i % 4 === 3 && v === 255) - 3;
    assert.deepEqual([...px.data.subarray(solid, solid + 3)], [255, 0, 0]);
  },
};

(async () => {
  for (const [name, run] of Object.entries(tests)) {
    try {
      await run();
    } catch (e) {
      e.message = `${name}: ${e.message}`;
      throw e;
    }
  }
  console.log(`${runtime}: render ok, ${Object.keys(tests).length} groups`);
})().catch((e) => { console.error(e); process.exit(1); });
