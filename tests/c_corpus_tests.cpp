// Differential check of psp_recomp --lang c against the C++ it lowers.
//
//   psprecomp_c_corpus_tests fixture OUT.elf
//       writes an executable with a few samples of every kind of instruction
//       the decoder knows (control flow aside), each followed by `jr $ra`.
//   psprecomp_c_corpus_tests compare CPP_LIBRARY C_LIBRARY FIXTURE
//   psprecomp_c_corpus_tests compare-cache CPP_LIBRARY C_SOURCES FIXTURE CACHE
//       (with PORTABLEKIT_C_CORPUS) compiles the C sources with libtcc into a
//       sealed cache, loads it with host/c_corpus_cache's own loader and
//       compares as above.
//       registers each corpus (built from that executable by
//       tests/codegen_c_test.py) in a Runtime of its own, runs every sample
//       from the same random state in both, and requires the same registers,
//       VFPU, control registers and guest memory afterwards.
//
// No game data: the instructions are pseudo-random words the decoder accepts.
#include "psprecomp/decoder.hpp"
#include "psprecomp/runtime.hpp"
#if defined(PORTABLEKIT_C_CORPUS)
#include "c_corpus_cache.hpp"
#endif

#include <dlfcn.h>

#include <filesystem>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kBase = 0x08804000u;
constexpr std::uint32_t kReturn = 0x08F00000u;  // $ra: outside the fixture
// What the samples' base registers point into: wide enough for any 16-bit
// displacement from them.
constexpr std::uint32_t kDataBase = 0x08900000u;
constexpr std::uint32_t kDataSize = 0x00030000u;
constexpr std::uint32_t kSamplesPerKind = 6u;

struct Random {
    std::uint64_t state;
    std::uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(state >> 32u);
    }
};

bool runs_alone(const psprecomp::DecodedInstruction &d) {
    using K = psprecomp::OpcodeKind;
    if (d.is_control_flow() || d.has_delay_slot()) return false;
    switch (d.kind) {
    case K::Syscall: case K::Unsupported: case K::Vfpu: case K::Break: case K::Extra: case K::Cache: return false;
    default: return true;
    }
}

std::vector<std::uint32_t> sample_words() {
    std::map<int, std::vector<std::uint32_t>> by_kind;
    Random random{0x5EEDC0DEull};
    for (std::uint32_t attempt = 0u; attempt < 40'000'000u; ++attempt) {
        const std::uint32_t word = random.next();
        const auto decoded = psprecomp::decode_allegrex(word);
        if (!runs_alone(decoded)) continue;
        auto &samples = by_kind[static_cast<int>(decoded.kind)];
        if (samples.size() < kSamplesPerKind) samples.push_back(word);
    }
    std::vector<std::uint32_t> words;
    for (const auto &[kind, samples] : by_kind) words.insert(words.end(), samples.begin(), samples.end());
    std::printf("%zu kinds, %zu samples\n", by_kind.size(), words.size());
    return words;
}

int write_fixture(const char *path) {
    std::vector<std::uint32_t> code;
    for (const std::uint32_t word : sample_words()) {
        code.push_back(word);
        code.push_back(0x03E00008u); // jr $ra
        code.push_back(0x00000000u); // nop
    }
    const std::uint32_t size = static_cast<std::uint32_t>(code.size() * 4u);
    std::vector<std::uint8_t> image(128u + size);
    const auto put16 = [&](std::size_t at, std::uint16_t v) { std::memcpy(&image[at], &v, 2); };
    const auto put32 = [&](std::size_t at, std::uint32_t v) { std::memcpy(&image[at], &v, 4); };
    std::memcpy(image.data(), "\x7f" "ELF\x01\x01\x01", 7);
    put16(16, 2); put16(18, 8); put32(20, 1); put32(24, kBase); put32(28, 52);
    put16(40, 52); put16(42, 32); put16(44, 1); put16(46, 40);
    put32(52, 1); put32(56, 128); put32(60, kBase); put32(64, kBase); put32(68, size); put32(72, size);
    put32(76, 5); put32(80, 16);
    std::memcpy(&image[128], code.data(), size);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));
    return out ? 0 : 1;
}

void *open(const char *path) {
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) std::fprintf(stderr, "%s\n", dlerror());
    return library;
}

// The state every sample starts from: random registers, half of them base
// addresses into a data block so that loads and stores reach guest RAM.
void seed(psprecomp::AllegrexContext &ctx, psprecomp::GuestMemory &memory, std::uint32_t pc, std::uint64_t seed) {
    Random random{seed};
    ctx = {};
    for (std::uint32_t i = 1u; i < 32u; ++i)
        ctx.gpr[i] = (random.next() & 1u) ? kDataBase + kDataSize / 2u + ((random.next() & 0x3FFCu) - 0x2000u)
                                          : random.next();
    ctx.gpr[31] = kReturn;
    ctx.hi = random.next();
    ctx.lo = random.next();
    for (float &value : ctx.fpr) {
        const std::uint32_t bits = random.next();
        // Mostly ordinary numbers, sometimes the special ones.
        std::uint32_t kind = random.next() % 16u;
        const std::uint32_t special[] = {0x7FC00000u, 0x7F800000u, 0xFF800000u, 0x00000000u, 0x80000000u};
        const std::uint32_t chosen = kind < 5u ? special[kind] : ((bits & 0x807FFFFFu) | (0x3C000000u + (bits % 0x08000000u)));
        std::memcpy(&value, &chosen, 4);
    }
    for (float &value : ctx.vfpu) {
        const std::uint32_t bits = random.next();
        const std::uint32_t chosen = (bits & 0x807FFFFFu) | (0x3C000000u + (bits % 0x08000000u));
        std::memcpy(&value, &chosen, 4);
    }
    // Prefixes: often the identity, sometimes swizzles, negation, saturation.
    for (std::uint32_t i = 0u; i < 3u; ++i) ctx.vfpu_ctrl[i] = (random.next() & 3u) == 0u ? random.next() & 0xFFFFFu
                                                                                      : (i < 2u ? 0xE4u : 0u);
    ctx.vfpu_ctrl[3] = random.next() & 0x3Fu;
    for (std::uint32_t i = 4u; i < 16u; ++i) ctx.vfpu_ctrl[i] = random.next();
    ctx.fcr31 = random.next() & 0x0181FFFFu;
    ctx.pc = pc;
    std::uint8_t *data = memory.raw_pointer(kDataBase, kDataSize);
    Random fill{seed * 31u + 7u};
    for (std::uint32_t offset = 0u; offset < kDataSize; offset += 4u) {
        const std::uint32_t value = fill.next();
        std::memcpy(data + offset, &value, 4);
    }
}

bool same(const psprecomp::AllegrexContext &a, const psprecomp::AllegrexContext &b) {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}

int compare(const char *cpp_path, const std::function<bool(psprecomp::Runtime &)> &install_c,
            const char *fixture_path) {
    std::ifstream fixture(fixture_path, std::ios::binary);
    const std::vector<char> image((std::istreambuf_iterator<char>(fixture)), std::istreambuf_iterator<char>());
    const auto word_at = [&image](std::uint32_t pc) {
        std::uint32_t word = 0u;
        const std::size_t offset = 128u + (pc - kBase);
        if (offset + 4u <= image.size()) std::memcpy(&word, &image[offset], 4);
        return word;
    };
    void *cpp_library = open(cpp_path);
    if (cpp_library == nullptr) return 1;
    const auto register_cpp =
        reinterpret_cast<void (*)(psprecomp::CorpusRuntime &)>(dlsym(cpp_library, "portablekit_corpus_register"));
    if (register_cpp == nullptr) {
        std::fprintf(stderr, "missing registration entry point\n");
        return 1;
    }
    psprecomp::Runtime cpp_runtime(32u * 1024u * 1024u);
    psprecomp::Runtime c_runtime(32u * 1024u * 1024u);
    register_cpp(cpp_runtime);
    if (!install_c(c_runtime)) return 1;

    std::size_t checked = 0u, failed = 0u;
    for (std::uint32_t pc = kBase;; pc += 12u) {
        const auto cpp_function = cpp_runtime.registered_function(pc);
        const auto c_function = c_runtime.registered_function(pc);
        if (cpp_function == nullptr && c_function == nullptr) break;
        if (cpp_function == nullptr || c_function == nullptr) {
            std::fprintf(stderr, "%08X registered in one corpus only\n", pc);
            return 1;
        }
        const std::uint32_t word = word_at(pc);
        for (std::uint64_t round = 0u; round < 32u; ++round) {
            psprecomp::AllegrexContext cpp_ctx, c_ctx;
            seed(cpp_ctx, cpp_runtime.memory(), pc, pc * 977u + round);
            seed(c_ctx, c_runtime.memory(), pc, pc * 977u + round);
            std::string cpp_error, c_error;
            try { cpp_runtime.invoke_generated(cpp_function, cpp_ctx); } catch (const std::exception &e) { cpp_error = e.what(); }
            try { c_runtime.invoke_generated(c_function, c_ctx); } catch (const std::exception &e) { c_error = e.what(); }
            const bool memory_same = std::memcmp(cpp_runtime.memory().raw_pointer(kDataBase, kDataSize),
                                                 c_runtime.memory().raw_pointer(kDataBase, kDataSize), kDataSize) == 0;
            ++checked;
            if (same(cpp_ctx, c_ctx) && memory_same && cpp_error == c_error) continue;
            if (++failed <= 20u) {
                std::fprintf(stderr, "%08X word %08X (%s) round %llu differs:%s%s\n", pc, word,
                             psprecomp::decode_allegrex(word).mnemonic.c_str(), static_cast<unsigned long long>(round),
                             memory_same ? "" : " memory", cpp_error == c_error ? "" : " error");
                for (std::uint32_t i = 0u; i < 32u; ++i)
                    if (cpp_ctx.gpr[i] != c_ctx.gpr[i])
                        std::fprintf(stderr, "  gpr%u %08X vs %08X\n", i, cpp_ctx.gpr[i], c_ctx.gpr[i]);
                for (std::uint32_t i = 0u; i < 32u; ++i)
                    if (std::memcmp(&cpp_ctx.fpr[i], &c_ctx.fpr[i], 4) != 0)
                        std::fprintf(stderr, "  fpr%u differs\n", i);
                for (std::uint32_t i = 0u; i < 128u; ++i)
                    if (std::memcmp(&cpp_ctx.vfpu[i], &c_ctx.vfpu[i], 4) != 0)
                        std::fprintf(stderr, "  vfpu%u differs\n", i);
                for (std::uint32_t i = 0u; i < 16u; ++i)
                    if (cpp_ctx.vfpu_ctrl[i] != c_ctx.vfpu_ctrl[i])
                        std::fprintf(stderr, "  vfpu_ctrl%u %08X vs %08X\n", i, cpp_ctx.vfpu_ctrl[i], c_ctx.vfpu_ctrl[i]);
                if (cpp_ctx.pc != c_ctx.pc || cpp_ctx.hi != c_ctx.hi || cpp_ctx.lo != c_ctx.lo || cpp_ctx.fcr31 != c_ctx.fcr31)
                    std::fprintf(stderr, "  pc/hi/lo/fcr31 differ\n");
                if (cpp_error != c_error)
                    std::fprintf(stderr, "  error: '%s' vs '%s'\n", cpp_error.c_str(), c_error.c_str());
            }
        }
    }
    std::printf("%zu runs, %zu differ\n", checked, failed);
    return failed == 0u && checked > 0u ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "fixture") == 0) return write_fixture(argv[2]);
    if (argc == 5 && std::strcmp(argv[1], "compare") == 0) {
        const char *c_path = argv[3];
        return compare(argv[2], [c_path](psprecomp::Runtime &runtime) {
            void *library = open(c_path);
            const auto register_c = library == nullptr ? nullptr
                : reinterpret_cast<void (*)(PsprecompCRuntime *, const PsprecompCServices *)>(
                      dlsym(library, "register_generated_functions"));
            if (register_c == nullptr) return false;
            register_c(reinterpret_cast<PsprecompCRuntime *>(static_cast<psprecomp::CorpusRuntime *>(&runtime)),
                       &psprecomp::corpus_c_services());
            return true;
        }, argv[4]);
    }
#if defined(PORTABLEKIT_C_CORPUS)
    if (argc == 6 && std::strcmp(argv[1], "compare-cache") == 0) {
        const std::filesystem::path sources = argv[3], cache = argv[5];
        return compare(argv[2], [&](psprecomp::Runtime &runtime) {
            portablekit::c_corpus::CompileOptions options;
            options.sources = portablekit::c_corpus::corpus_sources(sources, "recomp");
            options.cache_dir = cache;
            options.identity = "test fixture";
            portablekit::c_corpus::compile(options);
            const auto report = portablekit::c_corpus::load(cache, "test fixture", runtime);
            std::printf("cache: %zu objects, %zu bytes of code\n", report.objects, report.code_bytes);
            return report.objects == options.sources.size();
        }, argv[4]);
    }
#endif
    std::fprintf(stderr, "usage: %s fixture OUT.elf | compare CPP_LIBRARY C_LIBRARY FIXTURE\n", argv[0]);
    return 2;
}
