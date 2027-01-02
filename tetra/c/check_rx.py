"""src/services/tetra_phy.c (tetra/c/tetra_rx.c) on recordings made by tetra/py/tetra_tx.py's discriminator model:
the cell's SYNC and SYSINFO decoded from a clean signal, at 15 dB SNR, inverted, 3 kHz off frequency and after the
signal is gone for 3 s; a group call (tetra_mac.c, tetra_codec.c): found from its set-up, its speech frames decoded
bit for bit, its talker and its release; at 12 dB; end-to-end encrypted (nothing decoded); found by its speech alone
(late entry); on a cell that offers air interface encryption, only a call known to be clear; the same for direct mode
calls (tetra_dmo_tx.py), a data call (nothing decoded), and a cell's call after a direct mode one; a second group
call set up during a call: which one is kept. Built with the PC's
gcc (GCC=... for another one), nothing written in the tree.

  python tetra/c/check_rx.py

Exit: 0 all as expected, 1 not, 2 not built or not run.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
SERVICES = os.path.join(ROOT, 'src', 'services')
TX = os.path.join(ROOT, 'tetra', 'py', 'tetra_tx.py')
DMO_TX = os.path.join(ROOT, 'tetra', 'py', 'tetra_dmo_tx.py')
CELL = {'mcc': 302, 'mnc': 1, 'cc': 5, 'carrier': 1940, 'band': 4, 'la': 1234}


def gcc():
    """GCC from the environment, else gcc on the PATH, else MSYS2's UCRT64 gcc on Windows"""
    if os.environ.get('GCC'):
        return os.environ['GCC']
    msys = 'C:/msys64/ucrt64/bin/gcc.exe'
    return shutil.which('gcc') or (msys if os.name == 'nt' and os.path.exists(msys) else 'gcc')


def build(cc, out_dir):
    exe = os.path.join(out_dir, 'tetra_rx' + ('.exe' if os.name == 'nt' else ''))
    env = dict(os.environ)
    if os.path.dirname(cc):  # its DLLs and cc1 found by the PATH on Windows
        env['PATH'] = os.path.dirname(cc) + os.pathsep + env.get('PATH', '')
    cmd = [cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', SERVICES, '-o', exe, os.path.join(HERE, 'tetra_rx.c'),
           os.path.join(SERVICES, 'tetra_phy.c'), os.path.join(SERVICES, 'tetra_mac.c'),
           os.path.join(SERVICES, 'tetra_codec.c'), os.path.join(SERVICES, 'tetra_codebooks.c'), '-lm']
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=env)
    except OSError as e:
        sys.stderr.write('cannot run the C compiler %r: %s (set GCC to a gcc for this computer)\n' % (cc, e))
        sys.exit(2)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr + 'tetra_rx.c did not build with %s\n' % cc)
        sys.exit(2)
    return exe, env


def run(exe, env, path, *extra):
    out = subprocess.run([exe, path, *extra], capture_output=True, text=True, errors='replace', env=env).stdout
    got = {k: int(v) for k, v in re.findall(r'\b([a-z]+) (\d+)', out)}
    m = re.search(r'sync (\d+)/(\d+) sysinfo (\d+)', out)
    got['sync_ok'], got['sync_seen'], got['sysinfo'] = (int(x) for x in m.groups())
    m = re.search(r'lost (\d+)', out)
    got['lost'] = int(m.group(1))
    return out, got


CALL_FRAMES = 160  # 80 slots: about 4.8 s


def calls(exe, env, tmp):
    """the call cases: how many went wrong"""
    # (name, tetra_tx.py options, the call line wanted, its end wanted (clear / encrypted; None: no release sent),
    # decoded frames: 'all' bit exact, 'tail' the last ones sent bit exact, 'head' the first ones, not past
    # the middle, bit exact, a fraction at least, or 0)
    private = 'id 77 to 2620002 from 2620001, timeslots 0x2, set up\n'
    cases = (('call', [], 'id 77 to 1001 from 2620001, timeslots 0x2, set up\n', 'clear', 'all'),
             ('call 12 dB', ['--snr', '12'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up\n', 'clear', 0.9),
             ('encrypted', ['--e2e'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up, encrypted\n', 'encrypted',
              0),
             ('late entry', ['--late'], 'id 0 to 0 from 0, timeslots 0x2, found by its speech', None, 'tail'),
             # a cell that offers air interface encryption: only a call known to be clear decoded
             ('aie, clear', ['--aie'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up\n', 'clear', 'all'),
             ('aie, e2e', ['--aie', '--e2e'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up, encrypted\n',
              'encrypted', 0),
             ('aie, late', ['--aie', '--late'], 'id 0 to 0 from 0, timeslots 0x2, found by its speech, encrypted\n',
              None, 0),
             ('aie, set-up encrypted', ['--aie', '--setup-enc'],
              'id 0 to 0 from 0, timeslots 0x2, found by its speech, encrypted\n', None, 0),
             ('aie, taken', ['--aie', '--taken'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up\n', 'encrypted',
              'head'),
             # individual calls: a set-up without a channel, which comes when the call is answered
             ('private', ['--private', 'ack+connect'], private, 'clear', 'all'),
             ('private, caller first', ['--private', 'connect+ack'], private, 'clear', 'all'),
             ('private, called here', ['--private', 'ack'], private, 'clear', 'all'),
             ('private, rings', ['--call', '6', '--ring', '4', '--private', 'ack'], private, 'clear', 'all'),
             ('private, aie', ['--aie', '--call', '6', '--ring', '4', '--private', 'ack+connect'], private, 'clear',
              'all'),
             ('private, aie, caller first', ['--aie', '--private', 'connect+ack'], private, 'clear', 'all'),
             ('private, e2e', ['--e2e', '--private', 'ack+connect'], private[:-1] + ', encrypted\n', 'encrypted', 0),
             # one ringing while a group call is heard
             ('call, another rings', ['--rings'], 'id 77 to 1001 from 2620001, timeslots 0x2, set up\n', 'clear',
              'all'))

    def one(case):
        name, opts, want_call, want_end, want_frames = case
        raw, sent_path, got_path = (os.path.join(tmp, name.replace(' ', '_').replace(',', '') + x) for x in ('.raw', '.sent', '.got'))
        subprocess.run([sys.executable, '-B', TX, 'disc', raw, '13' if '6' in opts else '9', '--call', '1.5', '--call-frames', str(CALL_FRAMES),
                        '--frames-out', sent_path, '--seed', '5', *opts], check=True, capture_output=True)
        out, got = run(exe, env, raw, '256', os.path.splitext(raw)[0] + '.pcm', got_path)
        sent = np.fromfile(sent_path, np.uint8).reshape(-1, 274)
        dec = np.fromfile(got_path, np.uint8).reshape(-1, 274)
        wrong = []
        if not re.search(r'call at [\d.]+ s: ' + re.escape(want_call), out):
            wrong.append('the call')
        # the last to talk: the called party, or the calling one again (told so under its own call identifier)
        last = '2620001' if 'connect' in ' '.join(opts) else '2620002'
        if want_end and not re.search(r'call ended at [\d.]+ s, talker was %s, ' % last + want_end, out):
            wrong.append('its end')
        if want_frames == 'all':
            if dec.shape != sent.shape or not np.array_equal(dec, sent):
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif want_frames == 'tail':
            k = len(sent) - len(dec)
            if len(dec) < len(sent) * 0.8 or not np.array_equal(dec, sent[k:]):
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif want_frames == 'head':
            if not len(sent) * 0.4 < len(dec) <= len(sent) // 2 + 1 or not np.array_equal(dec, sent[:len(dec)]):
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif want_frames:
            if len(dec) < len(sent) * want_frames:
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif len(dec):
            wrong.append('%d slots decoded' % len(dec))
        return name, out, wrong

    bad = 0
    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        for name, out, wrong in pool.map(one, cases):
            print('%-10s %s' % (name, 'ok' if not wrong else 'WRONG ' + ', '.join(wrong)))
            print('    ' + out.strip().splitlines()[-1])
            bad += bool(wrong)
    return bad


def two_calls(exe, env, tmp):
    """a second group call set up during a call: how many cases went wrong"""
    # (name, tetra_tx.py options, the group the radio's filter takes (0: all), the call kept: the first one, its speech
    # decoded bit exact ('all'), or not looked at (None); else the second one takes its place)
    cases = (('2nd, other timeslot', ['--second', 'slot'], 0, True, 'all'),
             ('2nd, other carrier', ['--second', 'carrier'], 0, True, 'all'),
             ('2nd, aie, carrier', ['--aie', '--second', 'carrier'], 0, True, 'all'),
             ('2nd, late entry', ['--late', '--second', 'carrier'], 0, True, None),
             ('2nd, filtered out', ['--second', 'slot'], 1001, True, 'all'),
             ('2nd, first filtered', ['--second', 'slot'], 2002, False, None),
             ('2nd, first e2e', ['--e2e', '--second', 'slot'], 0, False, None),
             ('2nd, channel given', ['--second', 'channel'], 0, False, None))

    def one(case):
        name, opts, group, kept, want_frames = case
        raw, sent_path, got_path = (os.path.join(tmp, name.replace(' ', '_').replace(',', '') + x)
                                    for x in ('.raw', '.sent', '.got'))
        subprocess.run([sys.executable, '-B', TX, 'disc', raw, '9', '--call', '1.5', '--call-frames', str(CALL_FRAMES),
                        '--frames-out', sent_path, '--seed', '5', *opts], check=True, capture_output=True)
        out, _ = run(exe, env, raw, '256', os.path.splitext(raw)[0] + '.pcm', got_path, str(group))
        wrong = []
        if ('id 82 to 2002' in out) == kept:
            wrong.append('the second call ' + ('taken' if kept else 'not taken'))
        if want_frames == 'all':
            if not np.array_equal(np.fromfile(got_path, np.uint8), np.fromfile(sent_path, np.uint8)):
                wrong.append('frames')
        return name, out, wrong

    bad = 0
    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        for name, out, wrong in pool.map(one, cases):
            print('%-10s %s' % (name, 'ok' if not wrong else 'WRONG ' + ', '.join(wrong)))
            print('    ' + out.strip().splitlines()[-1])
            bad += bool(wrong)
    return bad


def direct(exe, env, tmp):
    """the direct mode cases (tetra/py/tetra_dmo_tx.py): how many went wrong"""
    # (name, its options, the discriminator's offset (Hz) and sign, the call wanted ('' none), decoded frames: 'all' bit
    # exact, 'tail' the last ones sent bit exact, a fraction at least, or 0)
    clear = 'id 0 to 1001 from 2620001, timeslots 0xF, set up\n'
    enc = 'id 0 to 1001 from 2620001, timeslots 0xF, set up, encrypted\n'
    cases = (('dmo', [], 0, 1, clear, 'all'),
             ('dmo 12 dB', ['--snr', '12'], 0, 1, clear, 0.9),
             ('dmo invert', ['--snr', '15'], 0, -1, clear, 0.95),
             ('dmo 3 kHz', ['--snr', '15'], 3000, 1, clear, 0.95),
             ('dmo late', ['--late'], 0, 1, clear, 'tail'),
             ('dmo e2e', ['--e2e'], 0, 1, enc, 0),
             ('dmo data', ['--data'], 0, 1, '', 0),
             ('dmo aie', ['--aie'], 0, 1, 'id 0 to 0 from 0, timeslots 0x0, found by its speech, encrypted\n', 0))

    def one(case):
        name, opts, off, sign, want_call, want_frames = case
        raw, sent_path, got_path = (os.path.join(tmp, name.replace(' ', '_') + x) for x in ('.raw', '.sent', '.got'))
        subprocess.run([sys.executable, '-B', DMO_TX, 'disc', raw, '--call-frames', str(CALL_FRAMES), '--frames-out',
                        sent_path, *opts], check=True, capture_output=True)
        x = np.fromfile(raw, '<i2').astype(np.int32) * sign + int(1.49 * off)
        np.clip(x, -32768, 32767).astype('<i2').tofile(raw)
        out, got = run(exe, env, raw, '256', os.path.splitext(raw)[0] + '.pcm', got_path)
        sent = np.fromfile(sent_path, np.uint8).reshape(-1, 274)
        dec = np.fromfile(got_path, np.uint8).reshape(-1, 274)
        wrong = []
        if got.get('dmo') != 1:
            wrong.append('not seen as direct mode')
        if not re.search(r'call at [\d.]+ s: ' + re.escape(want_call), out) if want_call else 'call at' in out:
            wrong.append('the call')
        if want_frames == 'all':
            if not np.array_equal(dec, sent):
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif want_frames == 'tail':
            if len(dec) < len(sent) * 0.8 or not np.array_equal(dec, sent[len(sent) - len(dec):]):
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif want_frames:
            if len(dec) < len(sent) * want_frames:
                wrong.append('frames (%d of %d slots)' % (len(dec), len(sent)))
        elif len(dec):
            wrong.append('%d slots decoded' % len(dec))
        return name, out, wrong

    bad = 0
    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        for name, out, wrong in pool.map(one, cases):
            print('%-10s %s' % (name, 'ok' if not wrong else 'WRONG ' + ', '.join(wrong)))
            print('    ' + out.strip().splitlines()[-1])
            bad += bool(wrong)
    # a cell's call (calls()) on the same frequency after a direct mode one: both decoded
    raw, got_path = (os.path.join(tmp, 'both' + x) for x in ('.raw', '.got'))
    for path, parts in ((raw, ('dmo.raw', 'call.raw')), (raw + '.sent', ('dmo.sent', 'call.sent'))):
        with open(path, 'wb') as f:
            for part in parts:
                with open(os.path.join(tmp, part), 'rb') as g:
                    f.write(g.read())
    out, got = run(exe, env, raw, '256', os.path.join(tmp, 'both.pcm'), got_path)
    good = np.array_equal(np.fromfile(got_path, np.uint8), np.fromfile(raw + '.sent', np.uint8)) and got.get('dmo') == 0
    print('%-10s %s' % ('dmo, cell', 'ok' if good else 'WRONG frames'))
    print('    ' + out.strip().splitlines()[-1])
    bad += not good
    return bad


def main():
    tmp = tempfile.mkdtemp(prefix='opendmr-tetra-')
    try:
        exe, env = build(gcc(), tmp)
        clean, noisy = os.path.join(tmp, 'clean.raw'), os.path.join(tmp, 'snr15.raw')
        subprocess.run([sys.executable, '-B', TX, 'disc', clean, '4'], check=True, capture_output=True)
        subprocess.run([sys.executable, '-B', TX, 'disc', noisy, '10', '--snr', '15', '--seed', '15'], check=True,
                       capture_output=True)
        x = np.fromfile(noisy, '<i2').astype(np.int32)
        inv, off, gap = (os.path.join(tmp, n + '.raw') for n in ('inv', 'off', 'gap'))
        np.clip(-x, -32768, 32767).astype('<i2').tofile(inv)
        np.clip(x + int(1.49 * 3000), -32768, 32767).astype('<i2').tofile(off)
        g = x.copy()
        g[38400 * 3:38400 * 6] = np.random.default_rng(3).normal(0, 3000, 38400 * 3).round()
        np.clip(g, -32768, 32767).astype('<i2').tofile(gap)
        # (name, file, synchronization bursts decoded at least, locks lost)
        cases = (('clean', clean, 3, 0), ('15 dB', noisy, 8, 0), ('inverted', inv, 8, 0),
                 ('3 kHz off', off, 8, 0), ('3 s gone', gap, 5, 1))
        bad = 0
        for name, path, want_sync, want_lost in cases:
            out, got = run(exe, env, path)
            wrong = [k for k, v in CELL.items() if got.get(k) != v]
            if got['sync_ok'] < want_sync or got['sysinfo'] < want_sync - 1 or got['lost'] != want_lost:
                wrong.append('counts')
            print('%-10s %s' % (name, 'ok' if not wrong else 'WRONG ' + ', '.join(wrong)))
            print('    ' + out.strip().splitlines()[-1])
            bad += bool(wrong)
        bad += calls(exe, env, tmp)
        bad += two_calls(exe, env, tmp)
        bad += direct(exe, env, tmp)
        return 1 if bad else 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
