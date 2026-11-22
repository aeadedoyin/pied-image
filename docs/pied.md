# PIED

PIED is the library's own lossless format ("middle-out"). For each pixel it predicts
the value by blending several sub-predictors: fixed ones, cross-channel ones
and two that learn as they go. Each predictor is weighted by how wrong it has
been nearby. The encoder learns a context tree for each image and stores it
in the header. Three context models are mixed and fed to an adaptive binary
range coder. Stripes are coded independently, so encode and decode use every
core. All of the math is integer, so a file decodes the same on every CPU.

The decoder rejects headers that claim more rows or columns than the data
could possibly encode.
