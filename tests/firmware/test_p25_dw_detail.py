"""src/app/dual_watch.c P25 detail line: the CC / HOLD by the NAC, the TG (its name when a call is received),
and the P25 trunk control channel's S meter. The C test is tools/p25_dw/test_detail.c."""
from testlib.cc import CProgram

P25_DW = CProgram('p25_dw_detail', sources=('tools/p25_dw/test_detail.c',))


def test_p25_dw_detail(check_c):
    check_c(P25_DW)
