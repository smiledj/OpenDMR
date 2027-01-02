"""src/services/sstv_store.c on a simulated flash: received images kept until the area is full, then the oldest replaced
(#778). The C test is tools/sstv/c/test_sstv_store.c"""
from testlib.cc import CProgram

SSTV_STORE = CProgram('sstv_store',
                      sources=('tools/sstv/c/test_sstv_store.c', 'tools/custom_data/flashsim.c',
                               'src/drivers/flash.c', 'src/services/sstv_store.c', 'src/services/sstv_modes.c'),
                      includes=('tools/custom_data', 'src/config', 'src/hal', 'src/drivers', 'src/services',
                                'src/freertos/include', 'src/freertos/portable/CK803'),
                      # clang on arm64: the CPU's register asm in src/hal/hal.h and portmacro.h, never called on the PC
                      flags=('-Wno-asm-operand-widths',))


def test_sstv_store(check_c):
    check_c(SSTV_STORE)
