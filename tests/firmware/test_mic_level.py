"""The automatic level of the digital modes' mic (#853): the C test is mic_level_test.c"""
from testlib.cc import CProgram

MIC_LEVEL = CProgram('mic_level', sources=('tests/firmware/mic_level_test.c', 'src/services/mic_level.c'),
                     includes=('src/services',))


def test_mic_level(check_c):
    check_c(MIC_LEVEL)
