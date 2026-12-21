# Makes the typing sounds (data/sfx_key_1.raw to sfx_key_6.raw) from "Keyboard Soundpack #1" by unicaegames (CC0).
# Usage: python3 tools/make_key_sounds.py "path/to/Single Keys"
# Each file is trimmed to the keypress, set to 48 kHz mono, and written as raw big-endian 16-bit audio, like the other clicks.
import sys, os, wave, numpy as np
from scipy.signal import resample_poly
src = sys.argv[1]; out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data')
PICK = [1, 7, 12, 18, 24, 30]
for n, k in enumerate(PICK, 1):
    w = wave.open(os.path.join(src, 'keypress-%03d.wav' % k))
    a = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(np.float64)
    a = resample_poly(a, 160, 147)                       # 44.1 kHz to 48 kHz
    env = np.abs(a); start = max(0, int(np.argmax(env > env.max() * 0.05)) - 240)   # keep 5 ms before the hit
    a = a[start:start + 8400]                            # about 175 ms
    a[-1200:] *= np.linspace(1, 0, 1200)
    a *= 19660 / np.abs(a).max()                         # same peak level as the other clicks
    open(os.path.join(out, 'sfx_key_%d.raw' % n), 'wb').write(np.round(a).astype('>i2').tobytes())
    print(n, 'keypress-%03d' % k, len(a))
