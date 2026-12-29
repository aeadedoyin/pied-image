# Node and Bun API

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

Async calls run off the JS thread. The `*Many` calls fan out across all cores
inside one native call, so they are not limited to libuv's four worker threads.
`loop` is the total number of plays, 0 meaning forever. `convert` keeps every
frame when going between GIF, WebP and APNG.

`decode`, `encode`, `convert`, `optimize`, `decodeAnimation` and
`encodeAnimation` also have `*Sync` forms, and
`optimizeFile` and `convertFile` work on paths. See [`js/index.d.ts`](../js/index.d.ts) for the full API.

## Rendering

`render` turns an image upright, crops, resizes, draws overlays and converts to
sRGB in one native call:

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

Without `format` the result holds raw pixels. The steps always run in the order
listed in [`js/index.d.ts`](../js/index.d.ts). Code written for sharp can use
[`pied-image/sharp`](sharp.md) instead.
