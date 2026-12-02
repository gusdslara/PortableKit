#pragma once

// A port that ships no recompiled code builds it on the player's device:
// the main executable when the game first starts, each module (overlays and
// stages) the first time it runs. Each goes through psp_recomp --lang c in
// process (psprecomp_codegen), TinyCC and the sealed cache
// (c_corpus_cache.hpp); the generated C is deleted as soon as the objects
// are sealed. Later runs only check the seal and load.
//
// Built with PORTABLEKIT_C_CORPUS. Messages go to stdout as "[c-corpus] ...".

#include "psprecomp/runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace portablekit::c_corpus {

// What a preparation step reports, for a progress screen.
struct Progress {
    std::string what;      // "Translating the game", "Compiling"...
    std::size_t done{};
    std::size_t total{};
};
using ProgressSink = std::function<void(const Progress &)>;

// Where the caches live: beside the game's executable unless set. A profile
// may also set PORTABLEKIT_C_CORPUS_COMPACT at build time to translate only
// what the analysis reaches (psp_recomp --compact), for a small device.
void set_cache_root(const std::filesystem::path &root);
[[nodiscard]] std::filesystem::path cache_root();

void set_progress_sink(ProgressSink sink);

// Whether the main executable's corpus is already prepared (sealed).
[[nodiscard]] bool main_corpus_ready(const std::filesystem::path &executable, const std::string &executable_sha256,
                                     std::uint32_t load_base);

// Prepares (when needed) and loads the main executable's corpus. Returns
// false, with the reason on stderr, when it cannot: the game then runs under
// the interpreter.
bool install_main_corpus(psprecomp::Runtime &runtime, const std::filesystem::path &executable,
                         const std::string &executable_sha256, std::uint32_t load_base);

// Prepares (when needed) and loads the corpus of a module whose code is at
// `base`: `excluded` holds byte ranges (import stubs) the corpus must leave to
// the HLE, `entry` is module_start. Returns false when it cannot.
bool install_module_corpus(psprecomp::Runtime &runtime, const std::string &name, std::uint32_t base,
                           std::span<const std::uint8_t> code, std::uint32_t entry,
                           const std::vector<std::pair<std::uint32_t, std::uint32_t>> &excluded);

// The minimal ELF executable psp_recomp reads for a module's raw code
// (tools/wrap_overlay.py in C++): one PT_LOAD, .text split around `excluded`.
[[nodiscard]] std::vector<std::uint8_t> wrap_module_elf(std::span<const std::uint8_t> code, std::uint32_t base,
                                                        std::uint32_t entry,
                                                        const std::vector<std::pair<std::uint32_t, std::uint32_t>> &excluded);

} // namespace portablekit::c_corpus
