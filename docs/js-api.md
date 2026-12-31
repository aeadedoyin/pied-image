# Node and Bun

```js
const pied = require('pied-image');            // or: import pied from 'pied-image'

const smaller = await pied.optimize(buf, { effort: 6 });
const webp = await pied.convert(buf, 'webp', { quality: 85 });
const img = await pied.decode(buf);             // { width, height, channels, depth, data }
const many = await pied.optimizeMany(buffers);  // one native call, every core

const anim = await pied.decodeAnimation(gif);   // { width, height, loop, frames }
anim.frames[0].duration;                        // ms; each frame is a full image
const webpAnim = await pied.encodeAnimation(anim, 'webp', { lossless: true });
```

- Calls that return a promise do their work off the main JS thread, so your app
  stays responsive.
- For many images, use `optimizeMany`, `convertMany` or `decodeMany`. They use
  every core, while separate calls run at most four at a time by default.
- `loop` is how many times the animation plays. 0 means forever.
- `convert` keeps every frame between GIF, WebP and animated PNG. Other formats
  get only the first frame.
- `optimizeFile` and `convertFile` take file paths instead of buffers.
- `decode`, `encode`, `convert`, `optimize`, `render`, `drawText`,
  `decodeAnimation` and `encodeAnimation` have blocking versions ending in
  `Sync`, such as `decodeSync`.

[`js/index.d.ts`](../js/index.d.ts) lists every function and option.

## Resizing and watermarks

`render` does the usual editing steps in one call: turn the photo upright, crop,
resize, add overlays and convert to sRGB (the standard web colors).

```js
const { data, width, height } = await pied.render(photo, {
  width: 1600, height: 1600, fit: 'inside', withoutEnlargement: true,
  format: 'webp', quality: 80,
});

const mark = await pied.drawText({ text: 'Acme Studio', size: 200 });
await pied.render(photo, {
  width: 1600, format: 'jpeg',
  overlays: [
    { input: logoSvg, gravity: 'southeast', opacity: 0.6 },
    { input: mark, at: [{ x: 400, y: 300 }], width: 300, height: 40, rotate: -30 },
  ],
});

pied.probe(photo);          // { format, width, height, orientation, pages, ... }
pied.setConcurrency(4);     // thread cap for the whole process
```

- Leave out `format` to get raw pixels instead of a finished file.
- The steps always run in the order listed under `RenderOptions` in
  [`js/index.d.ts`](../js/index.d.ts), whatever order you write them in.
- With `render`, quality defaults to 80 and effort to 4. In the other calls
  they default to 90 and 6.

Already using sharp? [`pied-image/sharp`](sharp.md) accepts the same calls.
