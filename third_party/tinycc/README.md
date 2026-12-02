# TinyCC (libtcc)

A port that ships no recompiled code compiles the player's C corpus
(`psp_recomp --lang c`, [docs/C_CORPUS.md](../../docs/C_CORPUS.md)) on the
device with libtcc, built here as a separate shared library, `libtcc.so`.

- Project: TinyCC, https://repo.or.cz/tinycc.git (mirror:
  https://github.com/TinyCC/tinycc)
- Revision: `43c7708b85681a2fd4451c8a541af4494a8919b2`
- `source.zip`: the complete, unmodified upstream source, SHA-256
  `f660447b16d6e0efe27ba8a9122aa45ee950f84b574eeb8dd1e86bc8ad34c0ea`.
  `tinycc.cmake` checks it before building.
- Licence: LGPL-2.1-or-later. The text is in `COPYING` (the upstream file) and
  in each source file's header.

## What this folder adds

- `tinycc.cmake` extracts `source.zip` into the build directory, writes
  `config.h` for the target (arm64, 32-bit ARM with EABI and VFP and the
  soft-float calling convention Android uses, or x86_64) and builds
  `libtcc.c` as `libtcc.so`. Only relocatable objects and in-memory linking
  are used: no system paths, run-time backtraces or bounds checking.
- `tccdefs_.h` is upstream `include/tccdefs.h` turned into a C string by
  upstream's own converter, so a cross build needs no host tool. To make it
  again from the extracted source:

  ```bash
  cc -DC2STR conftest.c -o c2str && ./c2str include/tccdefs.h tccdefs_.h
  ```

No game code or data is in this folder.

## Replacing the library

The framework uses libtcc only through the public API in `libtcc.h` and links
it as a shared library. A modified, compatible `libtcc.so` can replace the one
in a package. If it changes the code it generates, the sealed cache is built
again: the compiler's identity is part of the seal.

Any binary distribution of a port that uses it must ship this folder with it
or offer the same source at the same place.
