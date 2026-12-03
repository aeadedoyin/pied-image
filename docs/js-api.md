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

