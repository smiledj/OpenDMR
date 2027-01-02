"""The speaker's callsign of an M17 call through a hotspot (#830): the C test is m17/c/m17_originator_test.c"""
from testlib.cc import CProgram

M17_ORIGINATOR = CProgram('m17_originator', sources=('m17/c/m17_originator_test.c', 'src/services/m17_core.c',
                                                     'src/services/crc.c'), includes=('src/services',))


def test_m17_originator(check_c):
    check_c(M17_ORIGINATOR)
