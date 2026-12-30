#pragma once

// The recompiler as a library (psprecomp_codegen): what psp_recomp does, for a
// program that generates a corpus itself, such as a port preparing the
// player's game on the device. tools/codegen_main.cpp is its command line.

#include "psprecomp/common.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/program_analysis.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace psprecomp {

enum class CorpusLanguage : std::uint8_t {
    Cpp, // corpus_abi.hpp
    C,   // corpus_abi.h (docs/C_CORPUS.md)
};

struct AutoCodegenOptions {
    std::uint32_t load_base = kDefaultPspUserLoadBase;
    std::uint32_t unit_span_bytes = 0x4000u;
    // "recomp" for a main executable; anything else names an overlay corpus,
    // which stays out of the main executable's fast unit table.
    std::string symbol_prefix = "recomp";
    // Code outside the executable sections (--code START-END).
    std::vector<ExecutableRange> extra_code;
    // Only what the analysis reaches (--compact); the interpreter runs the rest.
    bool compact = false;
    CorpusLanguage language = CorpusLanguage::Cpp;
    // One line per step; without it they go to stderr.
    std::function<void(const std::string &)> progress;
};

struct AutoCodegenReport {
    std::size_t units{};
    std::size_t registered_entries{};
    std::size_t instructions{};
    std::size_t imports{};
    std::size_t rewritten_units{};
};

// psp_recomp ELF --auto OUTPUT_DIR [...]: writes the units, the registry and
// auto_codegen_report.json, leaving unchanged files untouched. One generation
// runs at a time in a process. Throws psprecomp::Error.
AutoCodegenReport generate_auto_corpus(const std::filesystem::path &elf_path, const std::filesystem::path &output_dir,
                                       const AutoCodegenOptions &options);

// psp_recomp ELF FUNCTIONS.csv OUTPUT.cpp: a hand-picked list of functions.
void generate_manual_corpus(const std::filesystem::path &elf_path, const std::filesystem::path &functions_csv,
                            const std::filesystem::path &output_cpp);

} // namespace psprecomp
