#!/usr/bin/env python3
"""Compile and run synthetic main/overlay registration and entry dispatch.

Usage: python3 tests/codegen_registration_test.py out/psp_recomp c++ [cmake]
Requires CMake and a native GCC-compatible C++ compiler on Unix; no game data.
"""
import pathlib
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def check_elf_templates(recompiler, compiler, root):
    # One relocated addiu in a PSP PRX. Moving the image changes its
    # immediate, so the template must read the value from its instance table.
    names = b'\0.text\0.rel.text\0.shstrtab\0'
    image = bytearray(256 + 4 * 40)
    image[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', image, 16, 0xFFA0, 8, 1, 0, 52, 256, 0, 52, 32, 1, 40, 4, 3)
    struct.pack_into('<8I', image, 52, 1, 128, 0, 0, 16, 16, 5, 16)
    struct.pack_into('<4I', image, 128, 0, 0x24020004, 0x03E00008, 0)
    struct.pack_into('<2I', image, 144, 4, 6)  # R_MIPS_LO16 at offset 4
    image[160:160 + len(names)] = names
    struct.pack_into('<10I', image, 296, 1, 1, 6, 0, 128, 16, 0, 0, 4, 0)
    struct.pack_into('<10I', image, 336, 7, 0x700000A0, 0, 0, 144, 8, 0, 1, 4, 8)
    struct.pack_into('<10I', image, 376, 17, 3, 0, 0, 160, len(names), 0, 0, 1, 0)
    prx = root / 'relocated.prx'
    prx.write_bytes(image)
    offsets = root / 'offsets'
    offsets.write_text('4\n')

    def generate(name, *options):
        output = root / name
        subprocess.run([recompiler, prx, '--auto', output, '0x08804000', *options], check=True, capture_output=True)
        return {p.name: p.read_bytes() for p in output.glob('*.cpp')}

    embedded = generate('embedded', '--prefix', 'fixture', '--elf-templates')
    assert embedded == generate('sidecar', '--prefix', 'fixture', '--templates', offsets)
    offsets.write_text('')
    assert embedded.keys() != generate('unmarked', '--prefix', 'fixture', '--templates', offsets).keys()
    generate('main-templates', '--elf-templates')
    directory = root / 'main-templates'
    body, = directory.glob('generated_t*.cpp')
    name = body.stem.removeprefix('generated_')
    runner = root / 'engine.cpp'
    runner.write_text('''#include "overlay_module.hpp"
#include <cassert>
#include <stdexcept>
using namespace psprecomp;
namespace psprecomp {
void NAME_entry(CorpusRuntime &, AllegrexContext &, std::uint16_t, AotFastView &, const std::uint32_t *);
}
static void invoke(CorpusRuntime &rt, AllegrexContext &ctx, const std::uint32_t *k) {
    AotFastView view{};
    NAME_entry(rt, ctx, 0, view, k);
}
static bool available;
extern "C" const portablekit::TemplateTable *portablekit_engine_template_table() {
    static const portablekit::TemplateEntry entry{ID, invoke};
    static const portablekit::TemplateTable table{1, &entry};
    return available ? &table : nullptr;
}
static CorpusFunction entry;
int main() {
    CorpusHostApi api{};
    api.register_function = [](CorpusRuntime &, std::uint32_t pc, CorpusFunction function, const char *) {
        if (pc == 0x08804000) entry = function;
    };
    api.chained_call = [](CorpusRuntime &, AllegrexContext &, AotFastView *) { return false; };
    CorpusProcessState process{};
    struct TestHost : CorpusRuntime {
        TestHost(const CorpusHostApi *a, const CorpusProcessState *p) : CorpusRuntime(a, p) {}
    } host(&api, &process);
    try { register_generated_functions(host); assert(false); }
    catch (const std::runtime_error &) { assert(entry == nullptr); }
    available = true;
    register_generated_functions(host);
    assert(entry);
    AllegrexContext ctx{};
    ctx.pc = 0x08804000;
    ctx.gpr[31] = 0x09900000;
    entry(host, ctx);
    assert(ctx.pc == ctx.gpr[31] && ctx.gpr[2] == 0x4004);
}
'''.replace('NAME', name).replace('ID', '0x' + name[1:] + 'ull'))
    executable = root / 'engine'
    subprocess.run([compiler, '-std=c++20', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'host'),
                    *directory.glob('*.cpp'), runner, '-o', executable], check=True)
    subprocess.run([executable], check=True)


def check(recompiler, compiler, cmake='cmake'):
    with tempfile.TemporaryDirectory(prefix='portablekit-registration-') as directory:
        root = pathlib.Path(directory)
        check_elf_templates(recompiler, compiler, root)
        # Two reachable return blocks, separated by unreachable words. The
        # branch targets offset 16; offset 8 is the untaken continuation.
        code = [0x10000003, 0x24020001, 0x03E00008, 0x24020002, 0x03E00008, 0x24020003, 0, 0]
        image = bytearray(128 + 4 * len(code))
        image[:7] = b'\x7fELF\x01\x01\x01'
        struct.pack_into('<HHIIIIIHHHHHH', image, 16,
                         2, 8, 1, 0x08804000, 52, 0, 0, 52, 32, 1, 40, 0, 0)
        struct.pack_into('<IIIIIIII', image, 52,
                         1, 128, 0x08804000, 0x08804000, 4 * len(code), 4 * len(code), 5, 16)
        struct.pack_into('<' + 'I' * len(code), image, 128, *code)
        elf = root / 'fixture.elf'
        elf.write_bytes(image)
        for compact in (False, True):
            generated = root / ('compact' if compact else 'full')
            prefix = 'compact' if compact else 'recomp'
            registry = 'register_compact_functions' if compact else 'register_generated_functions'
            subprocess.run([recompiler, str(elf), '--auto', str(generated),
                            '0x08804000', '16', '--prefix', prefix] +
                           (['--compact'] if compact else []), check=True, capture_output=True)
            sources = sorted(generated.glob('*.cpp'))
            load = ''
            arguments = []
            if compact:
                # No host target exists. Building this module must not build
                # or link a host, and loading it must need no host exports.
                (generated / 'meta.txt').write_text(
                    'base=0x08804000\nsize=32\ncode_size=32\nhash=0x1\nname=fixture\n')
                (root / 'CMakeLists.txt').write_text(f'''
cmake_minimum_required(VERSION 3.20)
project(OverlayCheck LANGUAGES CXX)
include("{ROOT}/cmake/PortableKit.cmake")
set(PSPRECOMP_OVERLAY_OPT_LEVEL s)
set_property(GLOBAL PROPERTY JOB_POOLS psprecomp_generated=2)
_portablekit_add_overlay(UnbuiltHost "{generated}/meta.txt" "{root}/modules")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(overlay_compact PRIVATE "LINKER:--no-undefined")
endif()
file(GENERATE OUTPUT "${{CMAKE_BINARY_DIR}}/module-path" CONTENT "$<TARGET_FILE:overlay_compact>")
''')
                build = root / 'build'
                subprocess.run([cmake, '-S', str(root), '-B', str(build),
                                '-DCMAKE_CXX_COMPILER=' + compiler], check=True, capture_output=True)
                subprocess.run([cmake, '--build', str(build), '--target', 'overlay_compact', '-j2'],
                               check=True, capture_output=True)
                arguments = [(build / 'module-path').read_text()]
                sources = []
                load = '''void *module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) { std::fprintf(stderr, "%s\\n", dlerror()); return 1; }
    const auto register_all = reinterpret_cast<void (*)(CorpusRuntime &)>(
        dlsym(module, "portablekit_register_overlay"));
    assert(register_all != nullptr);'''
                registry = 'register_all'
            runner = root / 'runner.cpp'
            runner.write_text('''#include "psprecomp/corpus_abi.hpp"
#include <cassert>
#include <cstdio>
#include <dlfcn.h>
#include <map>
using namespace psprecomp;
namespace psprecomp { void REGISTRY(CorpusRuntime &); }
static std::map<std::uint32_t, CorpusFunction> functions;
static std::map<std::uint32_t, CorpusEntryFunction> unit_entries;
static unsigned errors;
static void record(CorpusRuntime &, std::uint32_t pc, CorpusFunction function, const char *name) {
    assert(function != nullptr);
    assert(functions.emplace(pc, function).second);
    std::printf("%08X %s\\n", pc, name);
}
static void unit(CorpusRuntime &, std::uint32_t, std::uint32_t base, std::uint32_t,
                 CorpusFunction function, CorpusEntryFunction entry) {
    assert(function != nullptr && entry != nullptr);
    unit_entries.emplace(base, entry);
}
struct Host : CorpusRuntime {
    Host(const CorpusHostApi *api, const CorpusProcessState *process) : CorpusRuntime(api, process) {}
};
int main(int, char **argv) {
    CorpusHostApi api{};
    api.register_function = record;
    api.register_unit = unit;
    api.chained_call = [](CorpusRuntime &, AllegrexContext &, AotFastView *) { return false; };
    api.chained_unit = [](CorpusRuntime &, AllegrexContext &, std::uint32_t, AotFastView *) { return false; };
    api.unsupported = [](CorpusRuntime &, std::uint32_t, std::uint32_t, const char *reason) {
        assert(std::strcmp(reason, "invalid internal function entry") == 0);
        ++errors;
    };
    CorpusProcessState process{};
    Host host(&api, &process);
    LOAD
    REGISTRY(host);
    constexpr std::uint32_t base = 0x08804000u, return_pc = base + 64u;
    const std::uint32_t expected_pc[] = {base + 16, return_pc, return_pc, base + 16,
                                       return_pc, base + 32, base + 32, base + 32};
    const std::uint32_t expected_v0[] = {1, 2, 2, 2, 3, 3, 0, 0};
    for (const auto &[pc, function] : functions) {
        AllegrexContext ctx{};
        ctx.pc = pc;
        ctx.gpr[31] = return_pc;
        function(host, ctx);
        assert(errors == 0 && ctx.pc == expected_pc[(pc - base) / 4]);
        assert(ctx.gpr[2] == expected_v0[(pc - base) / 4]);
        // Direct ids must select the same entries as PC dispatch.
        if (!unit_entries.empty()) {
            ctx = {};
            ctx.pc = pc;
            ctx.gpr[31] = return_pc;
            AotFastView view;
            unit_entries.at(pc & ~15u)(host, ctx, ((pc - base) % 16) / 4 + 1, view);
            assert(errors == 0 && ctx.pc == expected_pc[(pc - base) / 4]);
            assert(ctx.gpr[2] == expected_v0[(pc - base) / 4]);
        }
    }
    // A local return reaches emitted code in the full corpus, but leaves
    // through the dispatcher when the compact corpus has no entry there.
    AllegrexContext local{};
    local.pc = base + 16;
    local.gpr[31] = base + 24;
    functions.at(base + 16)(host, local);
    assert(errors == 0 && local.gpr[2] == 3);
    assert(local.pc == (functions.contains(base + 24) ? base + 32 : base + 24));
    // Reject below/above each unit, misalignment and holes in compact tables.
    for (std::uint32_t unit_base : {base, base + 16}) {
        for (std::uint32_t pc = unit_base - 4; pc <= unit_base + 16; ++pc) {
            if (pc >= unit_base && pc < unit_base + 16 && functions.contains(pc)) continue;
            AllegrexContext ctx{};
            ctx.pc = pc;
            const auto before = errors;
            functions.at(unit_base)(host, ctx);
            assert(errors == before + 1 && ctx.pc == pc);
        }
    }
}
'''.replace('REGISTRY', registry).replace('LOAD', load))
            executable = root / 'registration'
            subprocess.run([compiler, '-std=c++20', '-O2', '-I' + str(ROOT / 'include'),
                            *map(str, sources), str(runner),
                            '-o', str(executable)] + (['-ldl'] if sys.platform == 'linux' else []), check=True)
            actual = subprocess.check_output([str(executable), *arguments], text=True).splitlines()
            offsets = (0, 8, 16) if compact else range(0, 32, 4)
            expected = [f'{0x08804000 + offset:08X} recomp_unit_{prefix}_unit_{offset // 16:04d}'
                        for offset in offsets]
            assert actual == expected, (actual, expected)
    print('Generated registration and dispatch passed (main, templated main and compact overlay).')


if __name__ == '__main__':
    try:
        check(*sys.argv[1:])
    except subprocess.CalledProcessError as error:
        for output in (error.stdout, error.stderr):
            if output:
                sys.stderr.write(output.decode() if isinstance(output, bytes) else output)
        raise
