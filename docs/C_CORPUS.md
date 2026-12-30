# Corpora written in C

`psp_recomp --auto ... --lang c` writes a corpus in C instead of C++. The point is the compiler: C is what a small compiler that can run on the player's own device understands. TinyCC compiles a game's whole main corpus in seconds on a desktop, so a port can ship no recompiled code at all and build it from the player's disc the first time it runs.

The C corpus does exactly what the C++ one does. It is not a second code generator: the emitter writes the same C++ as always, and a final pass, `lower_to_c` in [`src/codegen.cpp`](../src/codegen.cpp), rewrites that text into C. Anything the pass does not recognise stops the generation with the line it is on, so a new emitter construct cannot reach a C compiler unnoticed.

## What C code sees of the runtime

[`include/psprecomp/corpus_abi.h`](../include/psprecomp/corpus_abi.h) is the C side of [`corpus_abi.hpp`](../include/psprecomp/corpus_abi.hpp). It is freestanding: it includes nothing, so the compiler needs no C library.

- `PsprecompCContext`, `PsprecompCFastView` and `PsprecompCRuntime` are `AllegrexContext`, `AotFastView` and the head of `CorpusRuntime` under C names. `src/runtime.cpp` checks every offset at compile time (`CorpusCLayout`).
- `PsprecompCServices` is one table of everything C cannot do inline: chaining, imports, stopping, unaligned words, the slow half of memory accesses, the `AllegrexContext` members that depend on the VFPU prefixes at run time, and the maths. `psprecomp::corpus_c_services()` returns it.
- Memory accesses stay inline (`PSPRECOMP_C_LOAD32` and friends), reading the view's fields from locals each unit entry declares, as `AotFastView` does in C++.
- VFPU vector moves and scalar registers whose register numbers are literals are expanded into plain array accesses at generation time, the way the C++ templates (`read_vfpu_vector_ct` and friends) do at compile time. The prefixed operations call the services.
- C units never name each other. A direct chain between units goes through `Runtime::invoke_chained_direct_entry`, which does what `CorpusRuntime::invoke_chained_direct` does with the template arguments as values. Each unit can therefore be compiled, relocated and loaded on its own.
- A unit's entry dispatch is a table of label addresses (`goto *`), not a `switch`: TinyCC turns a switch into a chain of compares, about 20 bytes a case.

A C corpus exports `register_generated_functions(PsprecompCRuntime *, const PsprecompCServices *)` (or `register_<prefix>_functions` for an overlay), `generated_corpus_source_sha256()` and `generated_corpus_c_abi_version()`. `open_corpus_library` and the overlay loader accept either language; [`host/overlay_module.c.in`](../host/overlay_module.c.in) is the C entry point of an overlay library. `PSPRECOMP_CORPUS_LIBRARY=<path>` runs a port with a corpus library in place of the linked one.

## What still runs in the interpreter

With the main corpus and the modules prepared on the device, the interpreter (`src/interpreter.cpp`) runs only:

- **A module's `module_start`**, once per load: the image it starts from is replaced as soon as it returns, so it is not worth compiling.
- **With `--compact`, code the analysis did not reach**, such as the target of a computed jump it could not resolve, until control arrives at a dispatcher entry. Without it every instruction word is an entry.
- **Anything whose preparation failed** (no space left, say). The reason goes to the log as `[c-corpus] ...`.

`PSPRECOMP_NO_INTERPRETER=1` stops at the first such address instead; `[interpreter] instructions=... entries=...`, printed when a run ends, counts them.

## A build with its owner's code in it

`-DPORTABLEKIT_C_CORPUS=ON -DPORTABLEKIT_EMBED_CORPUS=ON` also links the corpora found in the profile (`generated/`, `overlays/`), compiled by the build's own compiler, so a slow device has nothing to prepare. The linked main corpus runs only the executable it was generated from (`generated_corpus_source_sha256()`), and each module library only the image whose hash it carries; anything else is prepared on the device as usual. `tests/embed_corpus_test.py` checks both. Such a build contains the game's code: it is for the owner of the disc and is never given away.

## Errors

A compiler such as TinyCC writes no unwind tables, so a C++ exception thrown below a C corpus's frames cannot unwind through them. Every service catches it and jumps (`longjmp`) back to where the runtime entered generated code, `Runtime::invoke_generated`, which throws it again; the chaining depth is restored there. Everything skipped is generated code and depth guards, and the error ends the dispatch anyway.

## How it is checked

`tests/codegen_c_test.py` (ctest `portablekit_codegen_c`) builds an executable with six samples of each of the 128 instruction kinds the decoder knows outside control flow, generates both corpora from it, compiles them as libraries, and runs every sample from 32 random states in both, comparing registers, the VFPU, control registers, guest memory and any error. The C side can be compiled by any C compiler; with TinyCC at revision 43c7708 on x86_64 the 24 576 runs agree too.

## Size and speed

Measured on Metal Gear Solid: Portable Ops (ULUS-10202), main executable, 356 144 instructions, 118 units:

| | C++ | C |
| --- | --- | --- |
| Generation | 32 s | 33 s |
| Source | 78 MB | 68 MB (45 MB with `--compact`) |
| `.text`, clang -O1, armeabi-v7a | 28 MB | |
| `.text`, TinyCC, armeabi-v7a | | 62 MB (49 MB with `--compact`) |
| `.text`, TinyCC, arm64-v8a | | 88 MB before the dispatch tables and view locals; not measured since |
| TinyCC compile, x86_64 desktop | | 3.8 s for all 118 units |

TinyCC keeps nothing in registers, so each guest register access is three instructions. A register cache in locals would shrink it further; it is not done.
