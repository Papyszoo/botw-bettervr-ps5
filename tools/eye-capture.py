#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A Capture Both Eyes (Debug) folder (port/bettervr/xr/eye_capture.h), checked and made into a video.

    eye-capture.py FOLDER [--mp4 OUT.mp4] [--fps 60]

FOLDER is /data/botwvr/captures/<date-time> copied off the console: f00.png ... (the left eye on the left half, the
right eye on the right half of each), frames.csv and capture.txt. The script checks every PNG (signature, chunk
CRCs, the zlib stream, the size), checks frames.csv names them, and prints each frame's head yaw step and whether
the two eyes' views and images agree. With --mp4 it runs ffmpeg over the PNGs (ffmpeg on the PATH, libx264).
Exit status 1 when a PNG or the CSV is bad.
"""

import argparse
import csv
import os
import shutil
import struct
import subprocess
import sys
import zlib


def read_png(path):
    """(width, height, rows) of an 8-bit RGB PNG with no filters; raises ValueError when it is not one."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    at, chunks = 8, []
    while at < len(data):
        (size,) = struct.unpack(">I", data[at:at + 4])
        kind, body = data[at + 4:at + 8], data[at + 8:at + 8 + size]
        (crc,) = struct.unpack(">I", data[at + 8 + size:at + 12 + size])
        if zlib.crc32(kind + body) != crc:
            raise ValueError("bad CRC in %s" % kind.decode("latin1"))
        chunks.append((kind, body))
        at += 12 + size
    if [k for k, _ in chunks] != [b"IHDR", b"IDAT", b"IEND"]:
        raise ValueError("unexpected chunks")
    width, height, depth, colour, _, _, _ = struct.unpack(">IIBBBBB", chunks[0][1])
    if (depth, colour) != (8, 2):
        raise ValueError("not 8-bit RGB")
    raw = zlib.decompress(chunks[1][1])
    stride = 1 + width * 3
    if len(raw) != stride * height:
        raise ValueError("wrong data size")
    rows = []
    for y in range(height):
        if raw[y * stride] != 0:
            raise ValueError("filtered row")
        rows.append(raw[y * stride + 1:(y + 1) * stride])
    return width, height, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("folder")
    parser.add_argument("--mp4")
    parser.add_argument("--fps", type=int, default=60)
    args = parser.parse_args()

    with open(os.path.join(args.folder, "frames.csv"), newline="") as handle:
        rows = list(csv.DictReader(handle))
    bad = 0
    size = None
    for row in rows:
        path = os.path.join(args.folder, row["file"])
        try:
            width, height, _ = read_png(path)
        except (OSError, ValueError, zlib.error, struct.error) as error:
            print("BAD %s: %s" % (row["file"], error))
            bad += 1
            continue
        if size not in (None, (width, height)):
            print("BAD %s: %dx%d, not %dx%d" % (row["file"], width, height, *size))
            bad += 1
        size = (width, height)
    print("%d frames, %s a picture (both eyes side by side), %d bad" % (len(rows), "%dx%d" % size if size else "no size", bad))
    previous = None
    mismatched = 0
    for row in rows:
        render, shown = float(row["renderYawDeg"]), float(row["shownYawDeg"])
        step = "" if previous is None else " (%+.2f)" % (render - previous)
        if abs(float(row["leftYawDeg"]) - float(row["rightYawDeg"])) > 1.0:
            mismatched += 1
        print("%3s frame %s render yaw %8.3f%s shown %8.3f images %s/%s found %s copy %s us" % (
            row["n"], row["frame"], render, step, shown, row["leftImage"], row["rightImage"], row["poseFound"], row["copyUs"]))
        previous = render
    print("frames whose two eye views differ by more than 1 degree of yaw: %d" % mismatched)
    if args.mp4 and not bad:
        ffmpeg = shutil.which("ffmpeg")
        if not ffmpeg:
            print("ffmpeg is not on the PATH: no MP4")
            return 1
        command = [ffmpeg, "-y", "-loglevel", "error", "-framerate", str(args.fps), "-i", os.path.join(args.folder, "f%02d.png"),
                   "-c:v", "libx264", "-pix_fmt", "yuv420p", "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2", args.mp4]
        if subprocess.run(command).returncode != 0:
            return 1
        print("wrote %s" % args.mp4)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
