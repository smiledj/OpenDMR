"""src/services/p25_radio.c's Multisite: the sites heard, one picked (also during a call), its calls and the way back,
another channel after it. The C test is tools/p25_multisite/test_multisite.c"""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram

SRC = ('config', 'hal', 'drivers', 'services', 'dmr', 'ui', 'ui/text', 'ui/widgets', 'freertos/include',
       'freertos/portable/CK803')
P25 = tuple(sorted('p25/c/%s/%s' % (d, p.name) for d in ('p25', 'imbe') for p in (ROOT / 'p25' / 'c' / d).glob('*.c')))
MULTISITE = CProgram('p25_multisite', sources=('tools/p25_multisite/test_multisite.c', *P25),
                     includes=(*('src/' + d for d in SRC), 'p25/c/p25', 'p25/c/imbe', 'vocoder/c'),
                     flags=('-Wno-asm-operand-widths',  # clang on arm64, as tests/firmware/test_afrx_clock.py
                            '-Wno-unused-function'))  # clang: p25/c/imbe/imbe_ana.c, as tests/modules/test_p25.py


@pytest.fixture(autouse=True, scope='module')
def submodules_checked_out():
    need_path(ROOT / 'p25' / 'c' / 'build.sh', 'p25', 'the p25 submodule is not checked out')
    need_path(ROOT / 'vocoder' / 'c', 'vocoder', 'the vocoder submodule is not checked out')


def test_p25_multisite(check_c):
    check_c(MULTISITE)
