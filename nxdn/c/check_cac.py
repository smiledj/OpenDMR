"""nxdn_core.c's receiver on a trunked system's control channel (RCCH outbound, TS 1-A 4.4.1 / 4.5.1.1), made here by
nxdn/py/tx.py and l2.py: every frame's CAC decoded with its RAN, NXDN48 and NXDN96, clean and with noise, and none
found in noise alone. Built with the PC's gcc (GCC=... for another one), nothing written in the tree.

  python nxdn/c/check_cac.py

Exit: 0 as expected, 1 not, 2 not built or not run.
"""
import os
import re
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
SERVICES = os.path.join(ROOT, 'src', 'services')
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, 'nxdn', 'py'))
import tx  # noqa: E402
from check_tx import gcc  # noqa: E402

FRAMES = 40
RAN = 37
# baud, SNR in the channel's bandwidth (None: no noise), the frames to decode at least (the first may be lost)
CASES = ((2400, None, FRAMES - 2), (2400, 14, FRAMES - 4), (4800, None, FRAMES - 2), (4800, 14, FRAMES - 4))


def discriminator(iq):
    """48 kHz I/Q -> the radio's 19.2 kHz FM recording (16 bits)"""
    f = np.angle(iq[1:] * np.conj(iq[:-1])) * tx.FS / (2 * np.pi)
    taps = np.sinc(2 * 8000 / tx.FS * np.arange(-64, 65)) * np.hamming(129)
    f = np.convolve(f, taps / taps.sum(), 'same')
    x = np.interp(np.arange(0, len(f) - 1, 2.5), np.arange(len(f)), f)
    return np.clip(np.round(x * 4), -32768, 32767).astype('<i2')


def build(out_dir):
    cc = gcc()
    exe = os.path.join(out_dir, 'test_core' + ('.exe' if os.name == 'nt' else ''))
    env = dict(os.environ)
    if os.path.dirname(cc):
        env['PATH'] = os.path.dirname(cc) + os.pathsep + env.get('PATH', '')
    cmd = [cc, '-O2', '-Wall', '-Wextra', '-I', SERVICES, '-o', exe, os.path.join(HERE, 'test_core.c'),
           os.path.join(SERVICES, 'nxdn_core.c'), os.path.join(SERVICES, 'fsk4.c'), '-lm']
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=env)
    except OSError as e:
        sys.stderr.write('cannot run the C compiler %r: %s\n' % (cc, e))
        sys.exit(2)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        sys.exit(2)
    return exe, env


def received(exe, env, path, x, baud):
    """-> (CACs decoded, the last one's RAN, SACCHs decoded)"""
    x.tofile(path)
    r = subprocess.run([exe, path], capture_output=True, text=True, env=dict(env, NXDN96=str(int(baud == 4800))))
    m = re.search(r'SACCH ok (\d+).*CAC ok (\d+) RAN (-?\d+)', r.stdout)
    if r.returncode or not m:
        sys.stderr.write(r.stdout + r.stderr)
        sys.exit(2)
    return int(m[2]), int(m[3]), int(m[1])


def main():
    bad = 0
    with tempfile.TemporaryDirectory() as d:
        exe, env = build(d)
        raw = os.path.join(d, 'x.raw')
        for baud, snr, least in CASES:
            iq = tx.modulate(tx.control_channel(FRAMES, RAN), baud, snr)
            n, ran, sacch = received(exe, env, raw, discriminator(iq), baud)
            ok = (n >= least) and (ran == RAN) and (sacch == 0)
            bad += not ok
            print('NXDN%d, %s: %d of %d CACs, RAN %d, %d SACCHs%s' %
                  (baud // 50, 'no noise' if snr is None else 'SNR %d dB' % snr, n, FRAMES, ran, sacch,
                   '' if ok else '  WRONG'))
        noise = (np.random.default_rng(3).standard_normal(60 * 19200) * 8000).clip(-32768, 32767).astype('<i2')
        for baud in (2400, 4800):
            n, _, _ = received(exe, env, raw, noise[:1 << 20], baud)
            bad += n != 0
            print('NXDN%d, 55 s of noise: %d CACs%s' % (baud // 50, n, '' if n == 0 else '  WRONG'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
