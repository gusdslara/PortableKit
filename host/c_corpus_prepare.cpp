#include "c_corpus_prepare.hpp"

#include "c_corpus_cache.hpp"
#include "portablekit_translator_id.h"

#include "psprecomp/codegen.hpp"
#include "psprecomp/common.hpp"
#include "psprecomp/sha256.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>

namespace portablekit::c_corpus {
namespace fs = std::filesystem;

namespace {

fs::path g_cache_root;
ProgressSink g_progress;
std::mutex g_prepare_mutex;

#if defined(PORTABLEKIT_C_CORPUS_COMPACT)
constexpr bool kCompact = true;
#else
constexpr bool kCompact = false;
#endif

void report(const std::string &what, std::size_t done, std::size_t total) {
    if (g_progress) g_progress(Progress{what, done, total});
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Generates `elf` into C, compiles and seals it in `cache`, and deletes the C.
void build(const fs::path &elf, const fs::path &cache, const std::string &identity,
           const psprecomp::AutoCodegenOptions &codegen, const std::string &label) {
    const fs::path sources = cache.string() + ".src";
    std::error_code ignored;
    fs::remove_all(sources, ignored);
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{sources};

    const auto started = std::chrono::steady_clock::now();
    report("Translating " + label, 0u, 1u);
    psprecomp::AutoCodegenOptions options = codegen;
    options.language = psprecomp::CorpusLanguage::C;
    std::size_t translated = 0u;
    options.progress = [&](const std::string &line) {
        if (line.find(" written") != std::string::npos) report("Translating " + label, ++translated, 0u);
    };
    const auto generated = psprecomp::generate_auto_corpus(elf, sources, options);
    const double translate_seconds = seconds_since(started);

    CompileOptions compile_options;
    compile_options.sources = corpus_sources(sources, options.symbol_prefix);
    compile_options.cache_dir = cache;
    compile_options.identity = identity;
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
    compile_options.definitions.push_back("PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH");
#endif
    compile_options.progress = [&](std::size_t done, std::size_t total) { report("Compiling " + label, done, total); };
    const auto compiling = std::chrono::steady_clock::now();
    compile(compile_options);
    std::cout << "[c-corpus] " << label << ": " << generated.units << " units, " << generated.instructions
              << " instructions; translated in " << translate_seconds << " s, compiled in "
              << seconds_since(compiling) << " s\n";
}

bool install(psprecomp::Runtime &runtime, const fs::path &cache, const std::string &identity,
             const std::function<void()> &make, const std::string &label) {
    std::lock_guard lock(g_prepare_mutex);
    try {
        std::string reason;
        if (!sealed(cache, identity, &reason)) {
            std::cout << "[c-corpus] " << label << ": preparing (" << reason << ")\n";
            make();
        }
        const auto started = std::chrono::steady_clock::now();
        const LoadReport loaded = load(cache, identity, runtime);
        std::cout << "[c-corpus] " << label << ": " << loaded.objects << " objects, "
                  << loaded.code_bytes / 1024u << " KiB of code, loaded in " << seconds_since(started) << " s\n";
        return true;
    } catch (const std::exception &error) {
        std::cerr << "[c-corpus] " << label << ": " << error.what() << "\n";
        return false;
    }
}

std::string hex(std::uint64_t value, int digits) {
    char text[32];
    std::snprintf(text, sizeof text, "%0*llX", digits, static_cast<unsigned long long>(value));
    return text;
}

std::uint64_t fnv1a64(std::span<const std::uint8_t> data) {
    std::uint64_t value = 0xCBF29CE484222325ull;
    for (const std::uint8_t byte : data) value = (value ^ byte) * 0x100000001B3ull;
    return value;
}

void write_bytes(const fs::path &path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path.string());
}

} // namespace

void set_cache_root(const fs::path &root) { g_cache_root = root; }
fs::path cache_root() { return g_cache_root; }
void set_progress_sink(ProgressSink sink) { g_progress = std::move(sink); }

namespace {
std::string main_identity(const std::string &executable_sha256, std::uint32_t load_base) {
    return "executable " + executable_sha256 + " base " + hex(load_base, 8) + (kCompact ? " compact" : " full") +
        " translator " PORTABLEKIT_TRANSLATOR_ID;
}
} // namespace

bool main_corpus_ready(const fs::path &executable, const std::string &executable_sha256, std::uint32_t load_base) {
    const fs::path root = g_cache_root.empty() ? executable.parent_path() / "c-corpus" : g_cache_root;
    return sealed(root / "main", main_identity(executable_sha256, load_base));
}

bool install_main_corpus(psprecomp::Runtime &runtime, const fs::path &executable, const std::string &executable_sha256,
                         std::uint32_t load_base) {
    if (g_cache_root.empty()) g_cache_root = executable.parent_path() / "c-corpus";
    const fs::path cache = g_cache_root / "main";
    const std::string identity = main_identity(executable_sha256, load_base);
    return install(runtime, cache, identity, [&] {
        std::error_code ignored;
        fs::create_directories(g_cache_root, ignored);
        psprecomp::AutoCodegenOptions options;
        options.load_base = load_base;
        options.compact = kCompact;
        build(executable, cache, identity, options, "the game");
    }, "main executable");
}

bool install_module_corpus(psprecomp::Runtime &runtime, const std::string &name, std::uint32_t base,
                           std::span<const std::uint8_t> code, std::uint32_t entry,
                           const std::vector<std::pair<std::uint32_t, std::uint32_t>> &excluded) {
    if (g_cache_root.empty()) return false;
    std::string safe = name;
    std::replace_if(safe.begin(), safe.end(), [](unsigned char c) { return !std::isalnum(c) && c != '_'; }, '_');
    const std::string prefix = "mod" + hex(base, 8) + "_" + safe + "_" + hex(fnv1a64(code), 16);
    std::string identity = "module " + prefix + " sha " + psprecomp::sha256_bytes(code) + " entry " + hex(entry, 8);
    for (const auto &[from, to] : excluded) identity += " x" + hex(from, 1) + "-" + hex(to, 1);
    identity += " translator " PORTABLEKIT_TRANSLATOR_ID;
    const fs::path cache = g_cache_root / "modules" / prefix;
    return install(runtime, cache, identity, [&] {
        fs::create_directories(cache.parent_path());
        const fs::path elf = cache.string() + ".elf";
        write_bytes(elf, wrap_module_elf(code, base, entry, excluded));
        struct Remove {
            fs::path path;
            ~Remove() {
                std::error_code ignored;
                fs::remove(path, ignored);
            }
        } remove{elf};
        psprecomp::AutoCodegenOptions options;
        options.load_base = base;
        options.symbol_prefix = prefix;
        build(elf, cache, identity, options, name);
    }, "module " + prefix);
}

std::vector<std::uint8_t> wrap_module_elf(std::span<const std::uint8_t> code, std::uint32_t base, std::uint32_t entry,
                                          const std::vector<std::pair<std::uint32_t, std::uint32_t>> &excluded) {
    constexpr std::uint32_t kEhdr = 52u, kPhdr = 32u, kShdr = 40u;
    static constexpr char kNames[] = "\0.text\0.shstrtab";
    const std::uint32_t size = static_cast<std::uint32_t>(code.size());
    if (entry == 0u) entry = base;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pieces;
    std::uint32_t cursor = 0u;
    auto sorted = excluded;
    std::sort(sorted.begin(), sorted.end());
    for (const auto &[start, end] : sorted) {
        if (start > cursor) pieces.emplace_back(cursor, std::min(start, size));
        cursor = std::max(cursor, end);
    }
    if (cursor < size) pieces.emplace_back(cursor, size);

    const std::uint32_t data_offset = kEhdr + kPhdr;
    const std::uint32_t names_offset = data_offset + size;
    const std::uint32_t names_size = sizeof kNames; // with the final NUL
    const std::uint32_t shdr_offset = names_offset + names_size;
    const auto section_count = static_cast<std::uint16_t>(pieces.size() + 2u);
    std::vector<std::uint8_t> elf(shdr_offset + section_count * kShdr, 0u);
    const auto put16 = [&](std::size_t at, std::uint16_t v) { std::memcpy(&elf[at], &v, 2); };
    const auto put32 = [&](std::size_t at, std::uint32_t v) { std::memcpy(&elf[at], &v, 4); };
    std::memcpy(elf.data(), "\x7f" "ELF\x01\x01\x01", 7);
    put16(16, 2u);              // ET_EXEC
    put16(18, 8u);              // EM_MIPS
    put32(20, 1u);
    put32(24, entry);
    put32(28, kEhdr);
    put32(32, shdr_offset);
    put32(36, 0x10A23001u);     // the PSP toolchain's flags
    put16(40, kEhdr);
    put16(42, kPhdr);
    put16(44, 1u);
    put16(46, kShdr);
    put16(48, section_count);
    put16(50, static_cast<std::uint16_t>(section_count - 1u));
    const std::uint32_t phdr[8] = {1u, data_offset, base, base, size, size, 5u, 0x10u};
    std::memcpy(&elf[kEhdr], phdr, sizeof phdr);
    std::memcpy(&elf[data_offset], code.data(), size);
    std::memcpy(&elf[names_offset], kNames, names_size);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto [start, end] = pieces[i];
        const std::uint32_t text[10] = {1u, 1u, 6u, base + start, data_offset + start, end - start, 0u, 0u, 4u, 0u};
        std::memcpy(&elf[shdr_offset + (i + 1u) * kShdr], text, sizeof text);
    }
    const std::uint32_t names[10] = {7u, 3u, 0u, 0u, names_offset, names_size, 0u, 0u, 1u, 0u};
    std::memcpy(&elf[shdr_offset + (pieces.size() + 1u) * kShdr], names, sizeof names);
    return elf;
}

} // namespace portablekit::c_corpus
