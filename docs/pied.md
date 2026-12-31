# The PIED format

PIED is pied's own lossless image format. Decoding a file gives back exactly the
pixels you put in.

It works by guessing. If you can guess a pixel from the ones before it, you only
need to store how far off the guess was, and small errors take little space.

1. **Guess each pixel.** Several predictors each make a guess. Some follow fixed
   rules, some use the other color channels, and two learn as they go. The
   guesses are blended, and predictors that have been accurate nearby count for
   more.
2. **Estimate the error.** The encoder builds a decision tree for each image
   (a context tree) and stores it in the file header. Three models that estimate
   how likely each error is are mixed together.
3. **Pack the bits.** An adaptive binary range coder uses those estimates to
   give likely values fewer bits.

The image is cut into stripes that don't depend on each other, so encoding and
decoding both use every core. All the math uses whole numbers, so a file decodes
the same on every CPU.

As a safety check, the decoder rejects files whose header claims more rows or
columns than the data could possibly hold.
