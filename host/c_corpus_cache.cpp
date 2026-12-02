#include "c_corpus_cache.hpp"

#include "psprecomp/corpus_abi.h"
#include "psprecomp/sha256.hpp"

#include <libtcc.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

#if defined(_WIN32)
#error "c_corpus_cache: no in-memory loader for Windows yet"
#endif
#include <elf.h>
#include <sys/mman.h>
#include <unistd.h>

namespace portablekit::c_corpus {
namespace fs = std::filesystem;

namespace {

// corpus_abi.h, the only header a C corpus includes: no include tree exists
// on the device. Embedded by CMake.
constexpr const char kCorpusAbiHeader[] =
#include "portablekit_corpus_abi_h.inc"
    ;

constexpr const char *kSealName = "seal.txt";
constexpr const char *kSealMagic = "portablekit-c-corpus 1";
constexpr std::size_t kMaxMessages = 8u;

#if defined(__aarch64__)
constexpr const char *kTarget = "arm64";
#elif defined(__arm__)
constexpr const char *kTarget = "arm";
#elif defined(__x86_64__)
constexpr const char *kTarget = "x86_64";
#else
#error "no TinyCC code generator for this target"
#endif

// libtcc keeps process-wide state; one compile at a time also bounds memory.
std::mutex g_compile_mutex;

struct Messages {
    std::vector<std::string> lines;
    static void sink(void *opaque, const char *message) {
        auto *self = static_cast<Messages *>(opaque);
        if (self->lines.size() < kMaxMessages) self->lines.emplace_back(message);
    }
    [[nodiscard]] std::string text(const std::string &what) const {
        std::string out = what;
        for (const std::string &line : lines) out += "\n  " + line;
        return out;
    }
};

void write_file(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) throw std::runtime_error("cannot write " + path.string());
}

std::string text_digest(const std::string &text) {
    return psprecomp::sha256_bytes({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

struct Seal {
    std::string identity;
    std::string compiler;
    struct Object {
        std::string name;
        std::string sha256;
        std::uintmax_t size{};
        std::string symbol;
    };
    std::vector<Object> objects;
};

std::string seal_body(const Seal &seal) {
    std::string body = std::string(kSealMagic) + "\n";
    body += "identity " + seal.identity + "\n";
    body += "compiler " + seal.compiler + "\n";
    for (const Seal::Object &object : seal.objects)
        body += "object " + object.name + " " + object.sha256 + " " + std::to_string(object.size) + " " +
            object.symbol + "\n";
    return body;
}

bool fail(std::string *reason, const std::string &why) {
    if (reason != nullptr) *reason = why;
    return false;
}

bool read_seal(const fs::path &cache_dir, const std::string &identity, Seal &seal, std::string *reason) {
    std::ifstream in(cache_dir / kSealName, std::ios::binary);
    if (!in) return fail(reason, "no seal");
    std::string body, line, closing;
    bool first = true;
    while (std::getline(in, line)) {
        if (line.rfind("seal ", 0) == 0) {
            closing = line.substr(5);
            break;
        }
        if (first && line != kSealMagic) return fail(reason, "unknown seal format");
        first = false;
        body += line + "\n";
        std::istringstream fields(line);
        std::string key;
        fields >> key;
        if (key == "identity") {
            seal.identity = line.substr(9);
        } else if (key == "compiler") {
            seal.compiler = line.substr(9);
        } else if (key == "object") {
            Seal::Object object;
            if (!(fields >> object.name >> object.sha256 >> object.size >> object.symbol) ||
                object.name.find('/') != std::string::npos || object.name.find('\\') != std::string::npos ||
                object.name.empty() || object.name[0] == '.')
                return fail(reason, "malformed seal entry");
            seal.objects.push_back(object);
        }
    }
    if (closing.empty() || closing != text_digest(body)) return fail(reason, "seal is incomplete or altered");
    if (seal.identity != identity) return fail(reason, "made from another game or translator");
    if (seal.compiler != compiler_identity()) return fail(reason, "made by another compiler or ABI");
    if (seal.objects.empty()) return fail(reason, "no objects");
    for (const Seal::Object &object : seal.objects) {
        std::error_code error;
        const auto size = fs::file_size(cache_dir / object.name, error);
        if (error) return fail(reason, "missing " + object.name);
        if (size != object.size || psprecomp::sha256_file(cache_dir / object.name) != object.sha256)
            return fail(reason, object.name + " does not match its seal");
    }
    return true;
}

// ---- The loader -----------------------------------------------------------

#if defined(__LP64__)
using Ehdr = Elf64_Ehdr;
using Shdr = Elf64_Shdr;
using Sym = Elf64_Sym;
using Rela = Elf64_Rela;
using Rel = Elf64_Rel;
inline std::uint32_t rel_type(std::uint64_t info) { return static_cast<std::uint32_t>(ELF64_R_TYPE(info)); }
inline std::uint32_t rel_symbol(std::uint64_t info) { return static_cast<std::uint32_t>(ELF64_R_SYM(info)); }
constexpr unsigned char kClass = ELFCLASS64;
#else
using Ehdr = Elf32_Ehdr;
using Shdr = Elf32_Shdr;
using Sym = Elf32_Sym;
using Rela = Elf32_Rela;
using Rel = Elf32_Rel;
inline std::uint32_t rel_type(std::uint32_t info) { return ELF32_R_TYPE(info); }
inline std::uint32_t rel_symbol(std::uint32_t info) { return ELF32_R_SYM(info); }
constexpr unsigned char kClass = ELFCLASS32;
#endif

#if defined(__aarch64__)
constexpr std::uint16_t kMachine = EM_AARCH64;
#elif defined(__arm__)
constexpr std::uint16_t kMachine = EM_ARM;
#else
constexpr std::uint16_t kMachine = EM_X86_64;
#endif

[[noreturn]] void bad(const fs::path &path, const std::string &why) {
    throw std::runtime_error(path.filename().string() + ": " + why);
}

std::uintptr_t align_up(std::uintptr_t value, std::uintptr_t alignment) {
    return alignment <= 1u ? value : (value + alignment - 1u) & ~(alignment - 1u);
}

template <class T>
T read_at(const std::vector<std::uint8_t> &file, std::size_t offset, const fs::path &path) {
    if (offset + sizeof(T) > file.size()) bad(path, "truncated");
    T value;
    std::memcpy(&value, file.data() + offset, sizeof(T));
    return value;
}

std::int64_t sign_extend(std::uint64_t value, unsigned bits) {
    const std::uint64_t sign = 1ull << (bits - 1u);
    return static_cast<std::int64_t>((value ^ sign) - sign);
}

void check_range(const fs::path &path, std::int64_t value, unsigned bits, const char *what) {
    const std::int64_t limit = 1ll << (bits - 1u);
    if (value < -limit || value >= limit) bad(path, std::string(what) + " out of range");
}

void patch32(std::uint8_t *at, std::uint32_t value) { std::memcpy(at, &value, 4); }
std::uint32_t peek32(const std::uint8_t *at) {
    std::uint32_t value;
    std::memcpy(&value, at, 4);
    return value;
}

struct Mapped {
    std::uint8_t *base{};
    std::size_t size{};
    std::size_t text_size{}; // page-rounded executable part at base
};

// Applies one relocation at `place` (an address in the mapping).
void relocate(const fs::path &path, std::uint32_t type, std::uint8_t *place, std::uint64_t symbol,
              std::int64_t addend, bool rela, std::uint64_t got_entry) {
    const auto p = reinterpret_cast<std::uint64_t>(place);
#if defined(__arm__) && !defined(__aarch64__)
    (void)rela;
    (void)got_entry;
    const std::uint32_t insn = peek32(place);
    switch (type) {
    case R_ARM_ABS32: patch32(place, insn + static_cast<std::uint32_t>(symbol)); return;
    case R_ARM_REL32: patch32(place, insn + static_cast<std::uint32_t>(symbol - p)); return;
    case R_ARM_PC24:
    case R_ARM_CALL:
    case R_ARM_JUMP24: {
        const std::int64_t a = sign_extend(insn & 0x00FFFFFFu, 24u) * 4;
        const std::int64_t value = static_cast<std::int64_t>(symbol) + a - static_cast<std::int64_t>(p);
        check_range(path, value, 26u, "branch");
        patch32(place, (insn & 0xFF000000u) | ((static_cast<std::uint32_t>(value) >> 2u) & 0x00FFFFFFu));
        return;
    }
    default: break;
    }
#elif defined(__aarch64__)
    (void)rela;
    const std::uint32_t insn = peek32(place);
    const std::uint64_t s_a = symbol + static_cast<std::uint64_t>(addend);
    const auto page = [](std::uint64_t address) { return address & ~0xFFFull; };
    const auto adrp = [&](std::uint64_t target) {
        const std::int64_t delta = static_cast<std::int64_t>(page(target) - page(p)) >> 12;
        check_range(path, delta, 21u, "adrp");
        const auto immediate = static_cast<std::uint32_t>(delta) & 0x1FFFFFu;
        patch32(place, (insn & 0x9F00001Fu) | ((immediate & 3u) << 29u) | ((immediate >> 2u) << 5u));
    };
    const auto low12 = [&](std::uint64_t target, unsigned shift) {
        const auto immediate = static_cast<std::uint32_t>((target & 0xFFFu) >> shift);
        patch32(place, (insn & ~(0xFFFu << 10u)) | (immediate << 10u));
    };
    switch (type) {
    case R_AARCH64_ABS64: std::memcpy(place, &s_a, 8); return;
    case R_AARCH64_ABS32: patch32(place, static_cast<std::uint32_t>(s_a)); return;
    case R_AARCH64_PREL32: patch32(place, static_cast<std::uint32_t>(s_a - p)); return;
    case R_AARCH64_PREL64: {
        const std::uint64_t value = s_a - p;
        std::memcpy(place, &value, 8);
        return;
    }
    case R_AARCH64_CALL26:
    case R_AARCH64_JUMP26: {
        const auto value = static_cast<std::int64_t>(s_a - p);
        check_range(path, value, 28u, "branch");
        patch32(place, (insn & 0xFC000000u) | ((static_cast<std::uint32_t>(value) >> 2u) & 0x03FFFFFFu));
        return;
    }
    case R_AARCH64_CONDBR19: {
        const auto value = static_cast<std::int64_t>(s_a - p);
        check_range(path, value, 21u, "branch");
        patch32(place, (insn & 0xFF00001Fu) | (((static_cast<std::uint32_t>(value) >> 2u) & 0x7FFFFu) << 5u));
        return;
    }
    case R_AARCH64_ADR_PREL_PG_HI21: adrp(s_a); return;
    case R_AARCH64_ADD_ABS_LO12_NC:
    case R_AARCH64_LDST8_ABS_LO12_NC: low12(s_a, 0u); return;
    case R_AARCH64_LDST16_ABS_LO12_NC: low12(s_a, 1u); return;
    case R_AARCH64_LDST32_ABS_LO12_NC: low12(s_a, 2u); return;
    case R_AARCH64_LDST64_ABS_LO12_NC: low12(s_a, 3u); return;
    case R_AARCH64_LDST128_ABS_LO12_NC: low12(s_a, 4u); return;
    case R_AARCH64_ADR_GOT_PAGE: adrp(got_entry); return;
    case R_AARCH64_LD64_GOT_LO12_NC: low12(got_entry, 3u); return;
    default: break;
    }
#else
    (void)rela;
    const std::uint64_t s_a = symbol + static_cast<std::uint64_t>(addend);
    switch (type) {
    case R_X86_64_64: std::memcpy(place, &s_a, 8); return;
    case R_X86_64_PC32:
    case R_X86_64_PLT32: {
        const auto value = static_cast<std::int64_t>(s_a - p);
        check_range(path, value, 32u, "rel32");
        patch32(place, static_cast<std::uint32_t>(value));
        return;
    }
    case R_X86_64_32: patch32(place, static_cast<std::uint32_t>(s_a)); return;
    case R_X86_64_32S: patch32(place, static_cast<std::uint32_t>(s_a)); return;
    case R_X86_64_GOTPCREL:
    case R_X86_64_GOTPCRELX:
    case R_X86_64_REX_GOTPCRELX: {
        const auto value = static_cast<std::int64_t>(got_entry + static_cast<std::uint64_t>(addend) - p);
        check_range(path, value, 32u, "GOT reference");
        patch32(place, static_cast<std::uint32_t>(value));
        return;
    }
    default: break;
    }
#endif
    bad(path, "unsupported relocation type " + std::to_string(type));
}

bool uses_got(std::uint32_t type) {
#if defined(__aarch64__)
    return type == R_AARCH64_ADR_GOT_PAGE || type == R_AARCH64_LD64_GOT_LO12_NC;
#elif defined(__x86_64__)
    return type == R_X86_64_GOTPCREL || type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX;
#else
    (void)type;
    return false;
#endif
}

} // namespace

std::string compiler_identity() {
    return std::string("tcc 43c7708 ") + kTarget + " c-abi " + std::to_string(PSPRECOMP_C_ABI_VERSION) +
        " services " + std::to_string(sizeof(PsprecompCServices));
}

std::vector<Source> corpus_sources(const fs::path &directory, const std::string &prefix) {
    std::vector<Source> sources;
    const std::regex unit(R"(generated_unit_([0-9]+)\.c)");
    const std::string registry = (prefix == "recomp" ? std::string("generated") : prefix) + "_registry.c";
    const std::string corpus = prefix == "recomp" ? std::string("generated_corpus") : prefix + "_corpus";
    for (const auto &entry : fs::directory_iterator(directory)) {
        const std::string name = entry.path().filename().string();
        std::smatch match;
        if (std::regex_match(name, match, unit))
            sources.push_back({entry.path(), "register_" + prefix + "_unit_" + std::to_string(std::stoul(match[1].str()))});
        else if (name == registry)
            sources.push_back({entry.path(), corpus + "_register_imports"});
    }
    // Units first, then the imports: an import wrapper replaces whatever a
    // unit registered at its stub, as in the C++ registry.
    std::sort(sources.begin(), sources.end(), [&](const Source &a, const Source &b) {
        const bool a_registry = a.path.filename() == registry, b_registry = b.path.filename() == registry;
        if (a_registry != b_registry) return b_registry;
        return a.path < b.path;
    });
    return sources;
}

void compile(const CompileOptions &options) {
    if (options.sources.empty()) throw std::runtime_error("nothing to compile");
    std::error_code ignored;
    const fs::path staging = options.cache_dir.string() + ".staging";
    fs::remove_all(options.cache_dir, ignored);
    fs::remove_all(staging, ignored);
    fs::create_directories(staging / "include" / "psprecomp");
    write_file(staging / "include" / "psprecomp" / "corpus_abi.h", kCorpusAbiHeader);

    Seal seal;
    seal.identity = options.identity;
    for (const std::string &definition : options.definitions) seal.identity += " -D" + definition;
    seal.compiler = compiler_identity();
    std::string defines;
    for (const std::string &definition : options.definitions) defines += " -D" + definition;
    std::map<std::string, bool> names;
    try {
        std::size_t done = 0u;
        for (const Source &source : options.sources) {
            if (options.progress) options.progress(done, options.sources.size());
            const std::string name = source.path.stem().string() + ".o";
            if (!names.emplace(name, true).second) throw std::runtime_error("two sources named " + name);
            const fs::path object = staging / name;
            {
                std::lock_guard lock(g_compile_mutex);
                TCCState *state = tcc_new();
                if (state == nullptr) throw std::runtime_error("libtcc: out of memory");
                Messages messages;
                tcc_set_error_func(state, &messages, &Messages::sink);
                tcc_set_output_type(state, TCC_OUTPUT_OBJ);
                tcc_set_options(state, ("-std=gnu11 -nostdinc -nostdlib" + defines).c_str());
                tcc_add_include_path(state, (staging / "include").string().c_str());
                const bool compiled = tcc_add_file(state, source.path.string().c_str()) >= 0;
                const bool written = compiled && tcc_output_file(state, object.string().c_str()) >= 0;
                tcc_delete(state);
                if (!written)
                    throw std::runtime_error(messages.text((compiled ? "writing " : "compiling ") +
                                                           source.path.filename().string()));
            }
            Seal::Object entry;
            entry.name = name;
            entry.size = fs::file_size(object);
            entry.sha256 = psprecomp::sha256_file(object);
            entry.symbol = source.register_symbol;
            seal.objects.push_back(entry);
            ++done;
        }
        if (options.progress) options.progress(done, options.sources.size());
        fs::remove_all(staging / "include");
        const std::string body = seal_body(seal);
        write_file(staging / kSealName, body + "seal " + text_digest(body) + "\n");
        fs::rename(staging, options.cache_dir);
    } catch (...) {
        fs::remove_all(staging, ignored);
        throw;
    }
}

bool sealed(const fs::path &cache_dir, const std::string &identity, std::string *reason) {
    Seal seal;
    return read_seal(cache_dir, identity, seal, reason);
}

void *load_object(const fs::path &path, const std::string &wanted, LoadReport *report) {
    std::vector<std::uint8_t> file;
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) bad(path, "cannot read");
        file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto header = read_at<Ehdr>(file, 0u, path);
    if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_ident[EI_CLASS] != kClass ||
        header.e_type != ET_REL || header.e_machine != kMachine || header.e_shentsize != sizeof(Shdr))
        bad(path, "not a relocatable object for this machine");
    std::vector<Shdr> sections(header.e_shnum);
    for (std::size_t i = 0; i < sections.size(); ++i)
        sections[i] = read_at<Shdr>(file, header.e_shoff + i * sizeof(Shdr), path);

    // Executable sections first, from the start of the mapping; everything
    // else that is allocated from the next page, then a GOT if needed.
    const std::uintptr_t page_size = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    std::vector<std::uintptr_t> offset_of(sections.size(), 0u);
    std::uintptr_t cursor = 0u;
    for (int pass = 0; pass < 2; ++pass) {
        for (std::size_t i = 0; i < sections.size(); ++i) {
            const Shdr &section = sections[i];
            if ((section.sh_flags & SHF_ALLOC) == 0u) continue;
            if (((section.sh_flags & SHF_EXECINSTR) != 0u) != (pass == 0)) continue;
            cursor = align_up(cursor, std::max<std::uintptr_t>(section.sh_addralign, 1u));
            offset_of[i] = cursor;
            cursor += section.sh_size;
        }
        if (pass == 0) cursor = align_up(cursor, page_size);
    }
    const std::uintptr_t text_size = [&] {
        std::uintptr_t end = 0u;
        for (std::size_t i = 0; i < sections.size(); ++i)
            if ((sections[i].sh_flags & SHF_ALLOC) != 0u && (sections[i].sh_flags & SHF_EXECINSTR) != 0u)
                end = std::max<std::uintptr_t>(end, offset_of[i] + sections[i].sh_size);
        return align_up(end, page_size);
    }();

    // Symbols, and the GOT slots relocations ask for.
    std::size_t symtab = 0u;
    for (std::size_t i = 0; i < sections.size(); ++i)
        if (sections[i].sh_type == SHT_SYMTAB) symtab = i;
    if (symtab == 0u) bad(path, "no symbol table");
    const Shdr &symbols_section = sections[symtab];
    const std::size_t symbol_count = symbols_section.sh_size / sizeof(Sym);
    std::vector<Sym> symbols(symbol_count);
    for (std::size_t i = 0; i < symbol_count; ++i)
        symbols[i] = read_at<Sym>(file, symbols_section.sh_offset + i * sizeof(Sym), path);
    const Shdr &strings = sections[symbols_section.sh_link];
    const auto name_of = [&](const Sym &symbol) {
        const std::size_t at = strings.sh_offset + symbol.st_name;
        if (at >= file.size()) bad(path, "bad symbol name");
        return std::string(reinterpret_cast<const char *>(file.data() + at),
                           strnlen(reinterpret_cast<const char *>(file.data() + at), file.size() - at));
    };
    std::map<std::uint32_t, std::uintptr_t> got_slot;
    std::uintptr_t common_cursor = cursor;
    std::vector<std::uintptr_t> common_offset(symbol_count, 0u);
    for (std::size_t i = 0; i < symbol_count; ++i) {
        if (symbols[i].st_shndx == SHN_COMMON) {
            common_cursor = align_up(common_cursor, std::max<std::uintptr_t>(symbols[i].st_value, 1u));
            common_offset[i] = common_cursor;
            common_cursor += symbols[i].st_size;
        }
    }
    cursor = align_up(common_cursor, sizeof(void *));
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const Shdr &section = sections[i];
        if (section.sh_type != SHT_RELA && section.sh_type != SHT_REL) continue;
        const bool rela = section.sh_type == SHT_RELA;
        const std::size_t entry_size = rela ? sizeof(Rela) : sizeof(Rel);
        for (std::size_t at = section.sh_offset; at + entry_size <= section.sh_offset + section.sh_size; at += entry_size) {
            const auto info = rela ? read_at<Rela>(file, at, path).r_info : read_at<Rel>(file, at, path).r_info;
            if (uses_got(rel_type(info)) && !got_slot.contains(rel_symbol(info))) {
                got_slot[rel_symbol(info)] = cursor;
                cursor += sizeof(void *);
            }
        }
    }
    const std::size_t total = std::max<std::uintptr_t>(align_up(cursor, page_size), page_size);

    void *memory = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) bad(path, "out of memory");
    auto *base = static_cast<std::uint8_t *>(memory);
    try {
        for (std::size_t i = 0; i < sections.size(); ++i) {
            const Shdr &section = sections[i];
            if ((section.sh_flags & SHF_ALLOC) == 0u || section.sh_type == SHT_NOBITS) continue;
            if (section.sh_offset + section.sh_size > file.size()) bad(path, "section outside the file");
            std::memcpy(base + offset_of[i], file.data() + section.sh_offset, section.sh_size);
        }
        const auto address_of = [&](std::uint32_t index) -> std::uint64_t {
            if (index >= symbol_count) bad(path, "bad symbol index");
            const Sym &symbol = symbols[index];
            if (symbol.st_shndx == SHN_UNDEF) {
                if (index == 0u) return 0u;
                bad(path, "undefined symbol " + name_of(symbol));
            }
            if (symbol.st_shndx == SHN_ABS) return symbol.st_value;
            if (symbol.st_shndx == SHN_COMMON) return reinterpret_cast<std::uint64_t>(base + common_offset[index]);
            if (symbol.st_shndx >= sections.size()) bad(path, "bad symbol section");
            return reinterpret_cast<std::uint64_t>(base + offset_of[symbol.st_shndx]) + symbol.st_value;
        };
        for (const auto &[index, slot] : got_slot) {
            const std::uint64_t value = address_of(index);
            const auto pointer = static_cast<std::uintptr_t>(value);
            std::memcpy(base + slot, &pointer, sizeof(pointer));
        }
        for (std::size_t i = 0; i < sections.size(); ++i) {
            const Shdr &section = sections[i];
            if (section.sh_type != SHT_RELA && section.sh_type != SHT_REL) continue;
            const Shdr &target = sections.at(section.sh_info);
            if ((target.sh_flags & SHF_ALLOC) == 0u) continue;
            const bool rela = section.sh_type == SHT_RELA;
            const std::size_t entry_size = rela ? sizeof(Rela) : sizeof(Rel);
            for (std::size_t at = section.sh_offset; at + entry_size <= section.sh_offset + section.sh_size;
                 at += entry_size) {
                std::uint64_t offset, info;
                std::int64_t addend = 0;
                if (rela) {
                    const auto entry = read_at<Rela>(file, at, path);
                    offset = entry.r_offset;
                    info = entry.r_info;
                    addend = static_cast<std::int64_t>(entry.r_addend);
                } else {
                    const auto entry = read_at<Rel>(file, at, path);
                    offset = entry.r_offset;
                    info = entry.r_info;
                }
                if (offset + 4u > target.sh_size) bad(path, "relocation outside its section");
                const std::uint32_t type = rel_type(info), symbol = rel_symbol(info);
                const auto slot = got_slot.find(symbol);
                const std::uint64_t got_entry =
                    slot != got_slot.end() ? reinterpret_cast<std::uint64_t>(base + slot->second) : 0u;
                relocate(path, type, base + offset_of[section.sh_info] + offset, address_of(symbol), addend, rela,
                         got_entry);
            }
        }

        void *found = nullptr;
        for (std::size_t i = 0; i < symbol_count; ++i) {
            if ((symbols[i].st_info >> 4u) == STB_GLOBAL && symbols[i].st_shndx != SHN_UNDEF &&
                name_of(symbols[i]) == wanted) {
                found = reinterpret_cast<void *>(static_cast<std::uintptr_t>(address_of(static_cast<std::uint32_t>(i))));
                break;
            }
        }
        if (found == nullptr) bad(path, "no symbol " + wanted);

        __builtin___clear_cache(reinterpret_cast<char *>(base), reinterpret_cast<char *>(base + text_size));
        if (text_size != 0u && mprotect(base, text_size, PROT_READ | PROT_EXEC) != 0)
            bad(path, "cannot make the code executable");
        if (report != nullptr) {
            ++report->objects;
            report->code_bytes += text_size;
            report->data_bytes += total - text_size;
        }
        return found;
    } catch (...) {
        munmap(memory, total);
        throw;
    }
}

LoadReport load(const fs::path &cache_dir, const std::string &identity, psprecomp::Runtime &runtime) {
    Seal seal;
    std::string reason;
    if (!read_seal(cache_dir, identity, seal, &reason)) throw std::runtime_error("C corpus cache rejected: " + reason);
    LoadReport report;
    std::vector<void (*)(PsprecompCRuntime *, const PsprecompCServices *)> registrations;
    registrations.reserve(seal.objects.size());
    for (const Seal::Object &object : seal.objects)
        registrations.push_back(reinterpret_cast<void (*)(PsprecompCRuntime *, const PsprecompCServices *)>(
            load_object(cache_dir / object.name, object.symbol, &report)));
    // Units first, imports last: a full corpus has code at the import stubs'
    // addresses too, and the HLE wrappers must replace it (as *_all.c does).
    auto *c_runtime = reinterpret_cast<PsprecompCRuntime *>(static_cast<psprecomp::CorpusRuntime *>(&runtime));
    const auto imports = [](const std::string &symbol) { return symbol.ends_with("_register_imports"); };
    for (const bool last : {false, true})
        for (std::size_t i = 0; i < registrations.size(); ++i)
            if (imports(seal.objects[i].symbol) == last) registrations[i](c_runtime, &psprecomp::corpus_c_services());
    return report;
}

} // namespace portablekit::c_corpus
