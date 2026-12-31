"""Run with python3 tests/player.py build/player-test. Requires ffmpeg with libvorbis."""
import os
import struct
import subprocess
import sys
import tempfile

# Synthetic stereo tone in a small STFS package with two audio entries.
ogg = subprocess.check_output([
    "ffmpeg", "-v", "error", "-f", "lavfi", "-i", "sine=frequency=440:duration=2",
    "-ac", "2", "-c:a", "libvorbis", "-f", "ogg", "-"
])
data = bytearray(4096 * 20)
data[:4] = b"CON "
struct.pack_into(">I", data, 0x340, 4096)
data[0x37B:0x37D] = bytes([1, 1])
struct.pack_into(">I", data, 0x395, 18)


def member(index, name, block, payload):
    entry = 8192 + index * 64
    data[entry:entry + len(name)] = name
    data[entry + 40] = len(name) | 64
    data[entry + 47] = block
    struct.pack_into(">HI", data, entry + 50, 65535, len(payload))
    start = 4096 * (block + 2)
    data[start:start + len(payload)] = payload


member(0, b"songs.dta", 1, b"""
(tone (name "Tone") (preview 500 1250)
  (song (name "plain") (pans (-1 1)) (vols (-3 -3))))
(other (name "Other") (song (name "unsupported")))
""")
assert len(ogg) < 7 * 4096
for i, name in enumerate([b"plain.mogg", b"unsupported.mogg"]):
    member(i + 1, name, 2 + i * 8, struct.pack("<II", 10 + i, 20) + bytes(12) + ogg)
with tempfile.TemporaryDirectory() as directory:
    path = os.path.join(directory, "test.con")
    with open(path, "wb") as package:
        package.write(data)
    subprocess.run([sys.argv[1], path], check=True, timeout=15,
                   env=dict(os.environ, ALSOFT_DRIVERS="null", QT_QPA_PLATFORM="offscreen"))
