#!/usr/bin/env python3
"""Check psp_recomp --lang c against the C++ it lowers, instruction by instruction.

Usage: python3 tests/codegen_c_test.py RUNNER PSP_RECOMP CXX CC

RUNNER is psprecomp_c_corpus_tests (tests/c_corpus_tests.cpp). It writes an
executable with samples of every instruction kind; both corpora are generated
from it, compiled as shared libraries, and run side by side from the same
random states. Needs a GCC-compatible C++ and C compiler on Unix; no game data.
"""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def main(runner, recompiler, cxx, cc):
    with tempfile.TemporaryDirectory(prefix='portablekit-c-corpus-') as directory:
        root = pathlib.Path(directory)
        elf = root / 'fixture.elf'
        subprocess.run([runner, 'fixture', str(elf)], check=True)
        for language in ('cpp', 'c'):
            generated = root / language
            subprocess.run([recompiler, str(elf), '--auto', str(generated), '--lang', language],
                           check=True, capture_output=True)
        (root / 'cpp' / 'corpus_entry.cpp').write_text((ROOT / 'host' / 'corpus_module.cpp.in').read_text())
        include = '-I' + str(ROOT / 'include')
        subprocess.run([cxx, '-std=c++20', '-O1', '-fPIC', '-shared', include, '-I' + str(root / 'cpp'), '-o',
                        str(root / 'cpp.so')] + [str(p) for p in sorted((root / 'cpp').glob('*.cpp'))], check=True)
        subprocess.run([cc, '-std=gnu11', '-O1', '-fPIC', '-shared', '-Wall', '-Wno-unused-label',
                        '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-unused-function',
                        '-Werror=implicit-function-declaration', include, '-o', str(root / 'c.so')]
                       + [str(p) for p in sorted((root / 'c').glob('*.c'))], check=True)
        return subprocess.run([runner, 'compare', str(root / 'cpp.so'), str(root / 'c.so'), str(elf)]).returncode


if __name__ == '__main__':
    if len(sys.argv) != 5:
        print(__doc__.strip(), file=sys.stderr)
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
