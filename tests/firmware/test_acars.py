"""The ACARS receiver (#759): src/services/acars_demod.c on synthetic audio of frames off the air (acars/c/acars_test.c),
src/services/acars_store.c on a simulated flash (acars/c/store_test.c)"""
from testlib.cc import CProgram

DEMOD = CProgram('acars', sources=('acars/c/acars_test.c', 'src/services/acars_demod.c'), includes=('src/services',))
STORE = CProgram('acars_store',
                 sources=('acars/c/store_test.c', 'tools/custom_data/flashsim.c', 'src/drivers/flash.c',
                          'src/services/acars_demod.c', 'src/services/flash_ring.c'),
                 includes=('tools/custom_data', 'src/config', 'src/hal', 'src/drivers', 'src/services',
                           'src/freertos/include', 'src/freertos/portable/CK803'),
                 # clang on arm64: the CPU's register asm in src/hal/hal.h and portmacro.h, never called on the PC
                 flags=('-Wno-asm-operand-widths',))


def test_acars_demod(check_c):
    check_c(DEMOD)


def test_acars_store(check_c):
    check_c(STORE)
