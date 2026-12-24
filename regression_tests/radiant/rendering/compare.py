#!/usr/bin/env python3
"""Compares two output directories of run.sh. Needs numpy, and sips from macOS to read images.

usage: compare.py REFERENCE OTHER [--out DIR] [--tolerance 40] [--limit 0.2]

A pixel matches if any pixel at most one step away in the other image differs by less than the tolerance in
all channels, so lines may be rasterised slightly differently. An image fails above LIMIT percent of pixels
that don't match. Maps have to be identical. With --out, writes reference | other | differences for each
image that fails.
"""
import argparse, filecmp, os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
import numpy as np

def read(path, work):
    bmp = os.path.join(work, "%d-%s.bmp" % (abs(hash(path)), os.path.basename(path)))
    subprocess.run(["sips", "-s", "format", "bmp", path, "--out", bmp], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    data = open(bmp, "rb").read()
    os.remove(bmp)
    offset = int.from_bytes(data[10:14], "little")
    width = int.from_bytes(data[18:22], "little", signed=True)
    height = int.from_bytes(data[22:26], "little", signed=True)
    channels = int.from_bytes(data[28:30], "little") // 8
    stride = (width * channels + 3) & ~3
    rows = np.frombuffer(data, np.uint8, stride * abs(height), offset).reshape(abs(height), stride)
    image = rows[:, :width * channels].reshape(abs(height), width, channels)[:, :, 2::-1]
    return image[::-1] if height > 0 else image

def unmatched(a, b, tolerance):
    a = a.astype(np.int16)
    padded = np.pad(b.astype(np.int16), ((1, 1), (1, 1), (0, 0)), mode="edge")
    best = np.full(a.shape[:2], 255, np.int16)
    for y in range(3):
        for x in range(3):
            best = np.minimum(best, np.abs(a - padded[y:y + a.shape[0], x:x + a.shape[1]]).max(axis=2))
    return best >= tolerance

def write(path, image):
    height, width = image.shape[:2]
    raw = path + ".bmp"
    rows = np.zeros((height, (width * 3 + 3) & ~3), np.uint8)
    rows[:, :width * 3] = image[::-1, :, ::-1].reshape(height, -1)
    header = b"BM" + (54 + rows.size).to_bytes(4, "little") + bytes(4) + (54).to_bytes(4, "little") + (40).to_bytes(4, "little") \
        + width.to_bytes(4, "little") + height.to_bytes(4, "little") + b"\1\0\x18\0" + bytes(24)
    open(raw, "wb").write(header + rows.tobytes())
    subprocess.run(["sips", "-s", "format", "png", raw, "--out", path], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.remove(raw)

def compare(name, args, work):
    a, b = os.path.join(args.reference, name), os.path.join(args.other, name)
    if not os.path.exists(b):
        return False, "missing"
    if filecmp.cmp(a, b, shallow=False):
        return True, "identical"
    if name.endswith(".map"):
        return False, "different map"
    x, y = read(a, work), read(b, work)
    if x.shape != y.shape:
        return False, "size %dx%d, was %dx%d" % (y.shape[1], y.shape[0], x.shape[1], x.shape[0])
    difference = unmatched(x, y, args.tolerance) | unmatched(y, x, args.tolerance)
    percent = 100 * difference.mean()
    ok = percent <= args.limit
    where = ""
    if difference.any():
        rows, columns = np.where(difference)
        where = " in x %d-%d y %d-%d" % (columns.min(), columns.max(), rows.min(), rows.max())
    if not ok and args.out:
        os.makedirs(args.out, exist_ok=True)
        marked = np.where(difference[:, :, None], np.array([255, 0, 0], np.uint8), y // 3)
        write(os.path.join(args.out, name.replace("/", "-")), np.concatenate([x, y, marked], axis=1))
    return ok, "%.3f%%%s" % (percent, where)

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("reference")
parser.add_argument("other")
parser.add_argument("--out")
parser.add_argument("--tolerance", type=int, default=40)
parser.add_argument("--limit", type=float, default=0.2)
args = parser.parse_args()
names = sorted(os.path.relpath(os.path.join(d, f), args.reference) for d, _, files in os.walk(args.reference) for f in files if f.endswith((".png", ".map")))
if not names:
    sys.exit("nothing to compare in " + args.reference)
with tempfile.TemporaryDirectory() as work, ThreadPoolExecutor(4) as pool:
    results = list(pool.map(lambda name: compare(name, args, work), names))
for name, (ok, text) in zip(names, results):
    if text != "identical":
        print("%-8s %-36s %s" % ("ok" if ok else "FAILED", name, text))
failed = sum(not ok for ok, _ in results)
print("%d compared, %d identical, %d failed" % (len(names), sum(t == "identical" for _, t in results), failed))
sys.exit(failed != 0)
