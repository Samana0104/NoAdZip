"""Run cross-platform video checks against the real worker using only the Python standard library."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import zlib

from worker_check import FINISHED, pack_string, read_message

FAILED = 5
RATE = b"24000/1001\n"
WIDTH = 19
HEIGHT = 13
TRACK_SIZES = {"browser.webm": 2, "cut.ts": 4 * 188, "zeros.mpg": 10}  # all blocks have to be found


def worker(program, archive, *, target=None, source=None, reject=False):
    request = pack_string(str(archive)) + pack_string(str(target or "")) + pack_string("") + pack_string("en-us")
    request += struct.pack("?", source is not None)
    if source is not None:
        request += pack_string(str(archive)) + struct.pack(">I", 1) + pack_string(str(source))
        request += struct.pack(">IIB", 0, 0, 1) + pack_string("")  # no explicit slots, normal compression
    # Keep stdin open until the result arrives. Closing it early requests cancellation.
    with tempfile.TemporaryFile() as errors, subprocess.Popen(
        [str(program), "--archive-worker"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors
    ) as child:
        timer = threading.Timer(30, child.kill)
        timer.start()
        try:
            child.stdin.write(struct.pack("<I", len(request)) + request)
            child.stdin.flush()
            while True:
                message = read_message(child.stdout)
                if message[0] >= FINISHED:
                    break
            child.stdin.close()
            code = child.wait(timeout=10)
            assert code == 0, (archive, code)
            assert message[0] == (FAILED if reject else FINISHED), (archive, message)
        finally:
            timer.cancel()
            if child.poll() is None:
                child.kill()
                child.wait()
            errors.seek(0)
            log = errors.read()
            if log:
                print(log.decode(errors="replace"), file=sys.stderr)
            assert b"runtime error:" not in log and b"ERROR: AddressSanitizer" not in log


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def image(index):
    header = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 6, 0, 0, 0)
    pixels = bytes((x * 17 + y * 37 + index * 83 + c * 11) % 256 if c < 3 else 255
                   for y in range(HEIGHT) for x in range(WIDTH) for c in range(4))
    stride = WIDTH * 4
    rows = b"".join(b"\x00" + pixels[p:p + stride] for p in range(0, len(pixels), stride))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    return png, rows


def check_frames(program, root):
    folder = root / "영상 frames"
    folder.mkdir()
    (folder / "fps.txt").write_bytes(RATE)
    for i in (3, 1, 2):
        (folder / f"frame{i:07}.png").write_bytes(image(i)[0])
    for suffix in ("avi", "mov", "mp4", "mkv"):
        movie = root / f"sequence.{suffix}"
        dest = root / suffix
        worker(program, movie, source=folder)
        worker(program, movie, target=dest)
        assert sorted(p.name for p in dest.iterdir()) == sorted(p.name for p in folder.iterdir())
        assert (dest / "fps.txt").read_bytes() == RATE
        for i in range(1, 4):
            png = (dest / f"frame{i:07}.png").read_bytes()
            assert png.startswith(b"\x89PNG\r\n\x1a\n")
            offset = png.index(b"IDAT") + 4
            assert zlib.decompress(png[offset:]) == image(i)[1], (suffix, i)
        rebuilt = root / f"rebuilt.{suffix}"
        worker(program, rebuilt, source=dest)
        assert rebuilt.read_bytes() == movie.read_bytes(), suffix
    (folder / "fps.txt").write_bytes(b"24/0")
    worker(program, root / "bad.avi", source=folder, reject=True)
    assert not (root / "bad.avi").exists()


def check_parts(program, root):
    packet = bytes.fromhex("47410010") + bytes(184)
    samples = {
        "avc.h264": bytes.fromhex("000000016742001e0000000168aa0000016588"),
        "obu.obu": bytes.fromhex("12000a0200013202abcd"),
        "ivf.ivf": struct.pack("<4sHH4sHHIIII", b"DKIF", 0, 32, b"VP80", 16, 16, 25, 1, 2, 0)
                   + struct.pack("<IQ", 4, 0) + b"abcd" + struct.pack("<IQ", 3, 1) + b"efg",
        "flash.flv": bytes.fromhex("464c5601010000000900000000090000020000000000000017010000000d"),
        "transport.ts": packet * 3,
        "bluray.m2ts": (bytes(4) + packet) * 3,
        "matroska.mkv": bytes.fromhex("1a45dfa38018538067ff1654ae6b88ae86d781018381011f43b67587a3858100008001"),
        "browser.webm": bytes.fromhex("1a45dfa38018538067ff1654ae6b88ae86d781018381011f43b675ffa38581000080011f43b675ffa3858100008001"),
        "cut.ts": packet * 4 + packet[:77],
        "zeros.mpg": bytes.fromhex("000001ba210001000180000100000000000001e000040102030400000000"),
    }
    for name, data in samples.items():
        original = root / name
        original.write_bytes(data)
        parts = root / (name + "-parts")
        worker(program, original, target=parts)
        if name in TRACK_SIZES:
            assert sum(p.stat().st_size for p in parts.glob("*-*.bin")) == TRACK_SIZES[name], name
        restored = root / ("copy-" + name)
        worker(program, restored, source=parts)
        assert restored.read_bytes() == data, name
        layout = parts / "layout.nazv"
        layout.write_bytes(layout.read_bytes()[:-1])
        worker(program, restored, source=parts, reject=True)
        assert restored.read_bytes() == data, "a failed write changed the previous output"
    for name in ("ivf.ivf", "flash.flv", "transport.ts", "bluray.m2ts", "matroska.mkv"):
        broken = root / ("bad-" + name)
        broken.write_bytes(samples[name][:-1])
        worker(program, broken, reject=True)


if __name__ == "__main__":
    executable = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        os.environ["NOADZIP_HOME"] = str(directory / "home")
        check_frames(executable, directory)
        check_parts(executable, directory)
    print("video worker checks passed")
