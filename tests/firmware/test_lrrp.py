"""src/services/lrrp.c and aprs_dmr.c, the positions over DMR: the C test is dmr_soft/c/lrrp_test.c."""
from testlib.cc import CProgram

LRRP = CProgram('lrrp', sources=('dmr_soft/c/lrrp_test.c', 'src/services/lrrp.c', 'src/services/aprs_dmr.c',
                                 'src/services/dmr_data.c', 'src/services/dmr_l2.c', 'src/services/crc.c'),
                includes=('src/services',))


def test_lrrp(check_c):
    check_c(LRRP)
