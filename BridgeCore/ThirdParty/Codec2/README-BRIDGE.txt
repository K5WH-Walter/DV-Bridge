Codec 2 (speech codec) - vendored source for the M17 link
============================================================

Origin   : https://github.com/drowe67/codec2   (David Rowe, VK5DGR, and contributors)
Commit   : 310777b1c6f1af0bc7c72f5b32f80f6fd9136962  (2026-03-17)
License  : GNU Lesser General Public License v2.1 - see COPYING in this folder.
Used for : M17 voice (Codec 2 3200 bps). Only the speech codec is included; the
           modem / FreeDV / LDPC parts of the upstream repository are not.

Differences from upstream (needed to build with MSVC, no functional change):

 1. codebook*.c are normally produced at build time by upstream's
    generate_codebook program. They were generated here by tools/gen_codebook.py
    (a re-implementation of that tool with the same output format) from the
    upstream codebook/*.txt files, and are checked in as plain source.
 2. MSVC has no C99 variable-length arrays. VLA declarations in codec2.c, lpc.c,
    lsp.c, newamp1.c, nlp.c, phase.c and quantise.c were turned into _alloca()
    pointers (and in lpc.c a fixed 33x33 array; in codec2.c "int M = 4" became an
    enum constant). Each patched file also gained "#include <malloc.h>".
 3. codec2/version.h is written by hand (upstream generates it with CMake).

The bridge only calls codec2_create/encode/decode/destroy for CODEC2_MODE_3200.
