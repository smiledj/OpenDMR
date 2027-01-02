"""Weather radio alerts (#800): src/services/same_demod.c, the SAME headers and the 1050 / 1750 Hz tones, on synthetic
audio (same/c/same_test.c); src/services/weather_store.c on a simulated flash (same/c/store_test.c)"""
from testlib.cc import CProgram

SAME = CProgram('same', sources=('same/c/same_test.c', 'src/services/same_demod.c'), includes=('src/services',))
STORE = CProgram('weather_store',
                 sources=('same/c/store_test.c', 'tools/custom_data/flashsim.c', 'src/drivers/flash.c',
                          'src/services/acars_demod.c', 'src/services/flash_ring.c'),
                 includes=('tools/custom_data', 'src/config', 'src/hal', 'src/drivers', 'src/services', 'src/ui',
                           'src/ui/text', 'src/graphics', 'src/freertos/include', 'src/freertos/portable/CK803'),
                 # clang on arm64: the CPU's register asm in src/hal/hal.h and portmacro.h, never called on the PC
                 flags=('-Wno-asm-operand-widths',))


def test_same_demod(check_c):
    check_c(SAME)


def test_weather_store(check_c):
    check_c(STORE)
