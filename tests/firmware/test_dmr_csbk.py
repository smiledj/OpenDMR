"""src/services/dmr_csbk.c: the call alert's and the radio check's CSBKs (#771), dmr_soft/c/csbk_test.c"""
from testlib.cc import CProgram

DMR_CSBK = CProgram('dmr_csbk', sources=('dmr_soft/c/csbk_test.c', 'src/services/dmr_csbk.c'),
                    includes=('src/services',))


def test_dmr_csbk(check_c):
    check_c(DMR_CSBK)
