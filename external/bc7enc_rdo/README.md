# About

This branch of bc7enc_rdo forked from [bc7enc_rdo][bc7enc_rdo] contains two
components (`bc7enc_rdo::rgbcx` and `bc7enc_rdo::ert`) used by KTX-Software with
some changes:

  - rgbcx: BC1, BC3, BC4, and BC5 encoders/decoders (+ added BC2 decoder).
  - ert: rate distortion optimization (RDO) (agnostic to encoders/decoders).

Changes:

  - added [[maybe_unused]] to silence compiler warnings about unused variables

Essentially: only what is absolutely necessary and not already provided by Basis
Universal is left. The following components have been removed:

  - bc7 encoder/decoder. See [Notes][#Notes] below.
  - CLI components.
  - utils.h/cpp because it relies on some heavy classes.
  - some anonymous union/struct definitions that are not necessarily needed.


If you need the BCn encoders/decoders, use the static library component
`bc7enc_rdo::rgbcx`.

If you need the RDO post processing, use the static library component
`bc7enc_rdo::ert`.

## Building

This is intended to be built as a static library dependency (see minimal
CMakeLists.txt).

Somewhere in your project's CMakeLists:

```bash
# Make sure bc7enc_rdo is built as a STATIC library
# Used to reset BUILD_SHARED_LIBS after forcing static builds
set( BUILD_SHARED_LIBS_RESET ${BUILD_SHARED_LIBS} )
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(path-to-bc7enc_rdo)
set(BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS_RESET})

# Then append it to your target's link dependencies
target_link_libraries(your_target PRIVATE bc7enc_rdo::rgbcx)
target_link_libraries(your_target PRIVATE bc7enc_rdo::ert)
```

## Notes

BC6HU/BC6HS HDR formats are already originally not supported by this repo.
Basis Universal provides bc6hu (emphasis on the **u**) encoder and bc6hu/bc6hs
decoders (grep `basist::astc_6x6_hdr::fast_encode_bc6h`).

BC7 encoder/decoder is not included because Basis Universal already provides a
much more capable encoder (grep `basist::bc7f::fast_pack_bc7_auto_rgba` and
`basist::bc7u::unpack_bc7` or, for basisu >= 2.5.0, see the higher quality
`encoder/basisu_bc7e_scalar.h`).

Notes about choice with BC1 vs. BC3 vs. BC7 (from Basisu wiki):

> bc7f encodes so rapidly (on average), that apart from lower VRAM consumption
> (4bpp vs. 8bpp) and better GPU texture cache efficiency, there's little need
> to use BC1 now. BC3 still has an advantage vs. BC7, because it very strongly
> separates how RGB is encoded from the alpha channel, in a predictable way.

Notes on BC2 vs. BC3:

> BC2 strictly encodes alpha values which results in almost always worse quality
> than the alpha blocks for BC3. This is why almost always BC3 is preferred
> (both use BC1 for RGB block).

## Compilation Notes

**Makes sure to compile with `-fno-strict-aliasing`** since the original
bc7enc_rdo repo was mainly developed and tested on MSVC (which doesn't do
excessive optimizations including strict aliasing).

There are pointer conversions all over the place and if strict aliasing is
enabled, these conversions are most likely UB (see strict aliasing rule or type
punning).

This can be re-written a way that complies with strict aliasing but a lot of
`memcpy`s have to be added which will result in the code being significantly
less readable (also questionable if there is any practical benefit to this
whatsoever).

## TODOs

There are some features that I'd like to add (from most important to least):

1. [] HDR RDO (basisu already implements HDR RDO => take aspiration from there)
1. [] BC6HS encoder (not planned currently)

## License

MIT License Rich Geldreich.

[bc7enc_rdo]: https://github.com/richgel999/bc7enc_rdo.git)
