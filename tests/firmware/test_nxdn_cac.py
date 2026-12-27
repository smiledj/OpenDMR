"""src/services/nxdn_core.c on a trunked NXDN system's control channel (#774): nxdn/c/check_cac.py does the checking"""
import subprocess
import sys

import pytest

from testlib import ROOT, need_module


def test_nxdn_cac(compiler):
    need_module('numpy')
    try:
        r = subprocess.run([sys.executable, '-B', str(ROOT / 'nxdn' / 'c' / 'check_cac.py')], cwd=str(ROOT),
                           env=dict(compiler.env, GCC=compiler.path), capture_output=True, text=True,
                           errors='replace', timeout=300)
    except subprocess.TimeoutExpired:
        pytest.fail('nxdn/c/check_cac.py did not finish in 300 s', pytrace=False)
    if r.returncode:
        pytest.fail('nxdn/c/check_cac.py exit %d\n%s' % (r.returncode, (r.stdout + r.stderr).strip()), pytrace=False)
