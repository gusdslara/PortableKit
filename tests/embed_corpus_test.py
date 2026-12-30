#!/usr/bin/env python3
"""A build with PORTABLEKIT_EMBED_CORPUS runs the code linked into it when the
executable is the one that code was made from, and prepares its own on the spot
(PORTABLEKIT_C_CORPUS) for any other. Never the interpreter in either case.

Usage: python3 tests/embed_corpus_test.py PSP_RECOMP CMAKE [WORK_DIR]

Builds the stand-in port in tests/embed_corpus around a made-up executable:
Unix, a C and C++ compiler; no game data.
"""
import hashlib
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
BASE = 0x08804000


def executable(step):
    """A loop that calls a function adding `step` to $s0, forever."""
    code = struct.pack('<8I',
                       0x24100000,                               # li    $s0, 0
                       0x0C000000 | (BASE + 0x18) >> 2, 0,       # jal   add; nop
                       0x1000FFFD, 0,                            # b     the jal; nop
                       0,
                       0x03E00008, 0x26100000 | step)            # add: jr $ra; addiu $s0, step
    info = struct.pack('<HBB28s5I', 0, 1, 1, b'embedtest', 0, 0, 0, 0, 0)
    names = b'\0.text\0.rodata.sceModuleInfo\0.shstrtab\0'
    image = code + info
    data_at = 52 + 32
    names_at = data_at + len(image)
    sections_at = (names_at + len(names) + 3) & ~3
    header = b'\x7fELF\x01\x01\x01'.ljust(16, b'\0') + struct.pack(
        '<HHIIIIIHHHHHH', 2, 8, 1, BASE, 52, sections_at, 0x10A23001, 52, 32, 1, 40, 4, 3)
    segment = struct.pack('<8I', 1, data_at, BASE, data_at + len(code), len(image), len(image), 5, 16)
    sections = [(0,) * 10,
                (1, 1, 6, BASE, data_at, len(code), 0, 0, 4, 0),
                (7, 1, 2, BASE + len(code), data_at + len(code), len(info), 0, 0, 4, 0),
                (names.index(b'.shstrtab'), 3, 0, 0, names_at, len(names), 0, 0, 1, 0)]
    body = (header + segment + image + names).ljust(sections_at, b'\0')
    return body + b''.join(struct.pack('<10I', *section) for section in sections)


def play(program, folder, elf):
    folder.mkdir()
    (folder / 'EBOOT.ELF').write_bytes(elf)
    environment = dict(os.environ, EMBED_TEST_SHA256=hashlib.sha256(elf).hexdigest(),
                       PSPRECOMP_NO_INTERPRETER='1', PSPRECOMP_MAX_DISPATCHES='5000',
                       EMBEDTEST_DATA_DIR=str(folder / 'data'), EMBEDTEST_NO_AUDIO='1')
    result = subprocess.run([str(program), str(folder)], env=environment, text=True, timeout=120,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return result.stdout


def main(recompiler, cmake, work):
    ours, other = executable(1), executable(2)
    profile = work / 'profile'
    (profile / 'host').mkdir(parents=True)
    (work / 'ours.elf').write_bytes(ours)
    subprocess.run([recompiler, str(work / 'ours.elf'), '--auto', str(profile / 'generated')], check=True,
                   capture_output=True)
    build = work / 'build'
    subprocess.run([cmake, '-S', str(ROOT / 'tests/embed_corpus'), '-B', str(build), '-DCMAKE_BUILD_TYPE=Release',
                    '-DTEST_PROFILE_DIR=' + str(profile), '-DPSPRECOMP_BUILD_TESTS=OFF', '-DPORTABLEKIT_C_CORPUS=ON',
                    '-DPORTABLEKIT_EMBED_CORPUS=ON'], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([cmake, '--build', str(build), '--target', 'EmbedCorpusGame', '-j', '4'], check=True,
                   stdout=subprocess.DEVNULL)
    program = build / 'bin/EmbedCorpusGame'
    failures = []

    def expect(output, what, present, absent):
        for text in present:
            if text not in output:
                failures.append('%s: no "%s"' % (what, text))
        for text in absent:
            if text in output:
                failures.append('%s: unexpected "%s"' % (what, text))
        if failures:
            print(output)

    same = play(program, work / 'same', ours)
    expect(same, 'its own executable', ['embedded, made from this executable', 'Dispatch limit reached'],
           ['[c-corpus]', 'interpreter]', 'No recompiled'])
    if (work / 'same/c-corpus').exists():
        failures.append('its own executable: a corpus was prepared on the spot')
    different = play(program, work / 'different', other)
    expect(different, 'another executable',
           ['embedded code is from another executable', 'main executable: preparing', 'Dispatch limit reached'],
           ['made from this executable', 'interpreter]', 'No recompiled'])
    for failure in failures:
        print('FAIL ' + failure, file=sys.stderr)
    if not failures:
        print('ok: embedded code runs its own executable; another one is prepared on the spot')
    return bool(failures)


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__.strip())
    if len(sys.argv) == 4:
        folder = pathlib.Path(sys.argv[3])
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        sys.exit(main(sys.argv[1], sys.argv[2], folder))
    with tempfile.TemporaryDirectory(prefix='portablekit-embed-') as directory:
        sys.exit(main(sys.argv[1], sys.argv[2], pathlib.Path(directory)))
