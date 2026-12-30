#pragma once

// A C corpus (psp_recomp --lang c) compiled on the player's device and kept as
// a sealed cache: one relocatable object per source, and seal.txt with each
// object's SHA-256, size and registration function, the identity of what was
// translated and of the compiler, closed by a SHA-256 over the whole list.
// Any mismatch means "prepare again", never "load anyway".
//
// TinyCC (third_party/tinycc) compiles; loading does not need it. Each object
// is self-contained (corpus_abi.h gives every unit its own compiler helpers),
// so the loader maps its sections, applies its relocations and makes its code
// executable, keeping nothing but the code and its data: no copy held by a
// compiler, and no branch from one object to another or to the program.

#include "psprecomp/runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace portablekit::c_corpus {

// TinyCC's revision and code generator, and the C corpus ABI. Part of the seal.
[[nodiscard]] std::string compiler_identity();

struct Source {
    std::filesystem::path path;
    // The function the loader calls to register the object's code:
    // void (PsprecompCRuntime *, const PsprecompCServices *).
    std::string register_symbol;
};

// The sources psp_recomp --lang c wrote into `directory` for a corpus with
// symbol prefix `prefix` ("recomp" for the main executable), with their
// registration functions; the all-units file (*_all.c) is left out.
[[nodiscard]] std::vector<Source> corpus_sources(const std::filesystem::path &directory, const std::string &prefix);

struct CompileOptions {
    std::vector<Source> sources;
    std::filesystem::path cache_dir; // replaced as a whole when the seal is written
    std::string identity;            // what was translated: disc, executable, translator
    std::function<void(std::size_t done, std::size_t total)> progress;
    // Extra -D options, e.g. "PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH". Part of the seal.
    std::vector<std::string> definitions;
};

// Compiles every source and seals the cache. On failure throws
// std::runtime_error with the compiler's first messages and leaves nothing
// partial behind; any previous cache in cache_dir is gone either way.
void compile(const CompileOptions &options);

// True when cache_dir holds a complete seal for `identity` whose objects all
// match it.
[[nodiscard]] bool sealed(const std::filesystem::path &cache_dir, const std::string &identity,
                          std::string *reason = nullptr);

struct LoadReport {
    std::size_t objects{};
    std::size_t code_bytes{};  // executable bytes mapped
    std::size_t data_bytes{};  // everything else mapped
};

// Checks the seal, then maps and relocates every object and calls its
// registration function with `runtime`. The code stays mapped for the life of
// the process: a replaced corpus's code may still be on a return path.
// Throws std::runtime_error.
LoadReport load(const std::filesystem::path &cache_dir, const std::string &identity, psprecomp::Runtime &runtime);

// One object: maps, relocates and returns the address of `symbol` (or throws).
// For tests and tools; load() uses it for every object of a seal.
void *load_object(const std::filesystem::path &object, const std::string &symbol, LoadReport *report = nullptr);

} // namespace portablekit::c_corpus
