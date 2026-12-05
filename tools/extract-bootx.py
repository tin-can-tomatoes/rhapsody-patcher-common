#!/usr/bin/env python3
"""Extract Apple's original BootX script header for the build.

    extract-bootx.py [-o FILE] [--scan] [--scan-limit SIZE] SOURCE

SOURCE is a disk image file or a block device (for example /dev/sdX) holding
an unpatched Rhapsody 5.6 / Mac OS X Server 1.2v3 installation, such as a disk
written from the 1.2v3 image. It is only ever opened for reading.

The header is the first 10429 bytes of the BootX file: it starts with
"<CHRP-BOOT>" and is followed by the loader program (XCOFF magic 01 DF). On a
disk written from the 1.2v3 image it sits at byte offset 758784, which is
tried first. Otherwise SOURCE is scanned for "<CHRP-BOOT>" and a candidate is
accepted only if its 10429 bytes have the MD5 of Apple's original header, so
any medium that stores BootX in one piece can be used.

The result is written to FILE (default: bootx/BootX-header.orig in the
repository). That file contains Apple's text: it is ignored by git and must
not be committed. Nothing is written unless the MD5 matches.

Exit status: 0 on success, 1 if no original header was found, 2 for usage or
I/O errors, 3 if only the patched header was found.
"""

import argparse
import errno
import hashlib
import os
import stat
import sys
import time

LENGTH = 10429
MAGIC = b"<CHRP-BOOT>"
XCOFF = b"\x01\xdf"
KNOWN_OFFSET = 758784
ORIG_MD5 = "2f6ac954858b4d776ac10ca590f456e6"
PATCHED_MD5 = {
    "c4ef4ddecc968378a9622c8b3d304e9f": "current patched header",
    "658aa46f6ae5fbcf7ab624acfa741cfa": "earlier patched header",
}
SECTOR = 512
CHUNK = 8 * 1024 * 1024          # multiple of SECTOR, for raw devices
PROGRESS_EVERY = 5.0             # seconds

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_OUT = os.path.join(REPO, "bootx", "BootX-header.orig")

PATCHED_ADVICE = ("this disk carries the patched header; use an unpatched image "
                  "or run the patcher's undo first")


def say(msg):
    sys.stderr.write(msg + "\n")
    sys.stderr.flush()


def parse_size(text):
    units = {"": 1, "K": 1 << 10, "M": 1 << 20, "G": 1 << 30, "T": 1 << 40}
    t = text.strip().upper().rstrip("B")
    num, unit = (t[:-1], t[-1]) if t and t[-1] in units else (t, "")
    try:
        return int(float(num) * units[unit])
    except ValueError:
        raise argparse.ArgumentTypeError("not a size: %r" % text)


def source_size(fd):
    """Size of a regular file or Linux block device, or None if unknown.
    Never seeks to the end."""
    st = os.fstat(fd)
    if stat.S_ISREG(st.st_mode):
        return st.st_size
    if stat.S_ISBLK(st.st_mode):
        try:
            import fcntl
            import struct
            BLKGETSIZE64 = 0x80081272
            buf = fcntl.ioctl(fd, BLKGETSIZE64, b"\0" * 8)
            return struct.unpack("Q", buf)[0]
        except (ImportError, OSError):
            return None
    return None


def pread_all(fd, offset, length):
    """Read up to length bytes at offset (sector-aligned reads, so that raw
    devices that require them work too). Returns fewer bytes only at the end."""
    start = offset - offset % SECTOR
    end = offset + length
    end += (-end) % SECTOR
    out = bytearray()
    pos = start
    while pos < end:
        piece = os.pread(fd, end - pos, pos)
        if not piece:
            break
        out += piece
        pos += len(piece)
    return bytes(out[offset - start:offset - start + length])


def classify(block):
    md5 = hashlib.md5(block[:LENGTH]).hexdigest()
    if len(block) >= LENGTH and md5 == ORIG_MD5:
        return "original"
    if md5 in PATCHED_MD5:
        return PATCHED_MD5[md5]
    return None


def fmt(n):
    for unit in ("bytes", "KiB", "MiB", "GiB", "TiB"):
        if n < 1024 or unit == "TiB":
            return ("%d %s" % (n, unit)) if unit == "bytes" else ("%.1f %s" % (n, unit))
        n /= 1024.0


def scan(fd, size, limit):
    """Scan from offset 0 for MAGIC. Returns (offset of an original header or
    None, list of (offset, description) of patched headers seen)."""
    patched = []
    known = [x for x in (size, limit) if x is not None]
    total = min(known) if known else None
    buf = b""
    base = 0                 # source offset of buf[0]
    pos = 0                  # next source offset to read
    search = 0               # index in buf where searching resumes
    t0 = last = time.monotonic()
    while limit is None or pos < limit:
        want = CHUNK if limit is None else min(CHUNK, limit - pos)
        try:
            data = os.pread(fd, want, pos)
        except OSError as e:
            say("read error at offset %d: %s; scan stopped there" % (pos, e.strerror))
            break
        if not data:
            break
        pos += len(data)
        buf += data
        # Check every marker whose whole 10429-byte window is in buf.
        last_full = len(buf) - LENGTH
        while last_full >= search:
            i = buf.find(MAGIC, search, last_full + len(MAGIC))
            if i < 0 or i > last_full:
                break
            what = classify(buf[i:i + LENGTH])
            follow = buf[i + LENGTH:i + LENGTH + 2]
            note = "" if len(follow) < 2 or follow == XCOFF else " (not followed by XCOFF magic)"
            if what == "original":
                say("found the original header at offset %d%s" % (base + i, note))
                return base + i, patched
            if what:
                say("found the %s at offset %d" % (what, base + i))
                patched.append((base + i, what))
            search = i + 1
        # Keep only what may still hold the start of an incomplete window.
        keep = max(search, last_full + 1, 0)
        buf = buf[keep:]
        base += keep
        search = 0
        now = time.monotonic()
        if now - last >= PROGRESS_EVERY:
            last = now
            rate = pos / max(now - t0, 1e-6)
            if total:
                eta = (total - pos) / rate if rate else 0
                say("  scanned %s of %s (%.0f%%), about %d s left"
                    % (fmt(pos), fmt(total), 100.0 * pos / total, eta))
            else:
                say("  scanned %s (%s/s)" % (fmt(pos), fmt(rate)))
    return None, patched


def same_file(a, b):
    try:
        return os.path.samefile(a, b)
    except OSError:
        return False


def write_out(path, data):
    d = os.path.dirname(os.path.abspath(path))
    os.makedirs(d, exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def main():
    ap = argparse.ArgumentParser(
        description="Extract Apple's original BootX script header from a "
                    "Rhapsody 1.2v3 disk image or block device (read-only).")
    ap.add_argument("source", help="disk image file or block device")
    ap.add_argument("-o", "--output", default=DEFAULT_OUT,
                    help="where to write the header (default: %(default)s)")
    ap.add_argument("--scan", action="store_true",
                    help="scan the whole source even if the patched header is at the usual offset")
    ap.add_argument("--scan-limit", type=parse_size, metavar="SIZE",
                    help="scan at most SIZE bytes (e.g. 2G); default: the whole source")
    args = ap.parse_args()

    if os.path.exists(args.output) and same_file(args.output, args.source):
        say("error: the output file is the source itself")
        return 2
    try:
        fd = os.open(args.source, os.O_RDONLY)
    except OSError as e:
        say("error: cannot open %s for reading: %s" % (args.source, e.strerror))
        if e.errno == errno.EACCES:
            say("(block devices usually need sudo; the output is still written as you)")
        return 2

    try:
        size = source_size(fd)
        found = None
        patched = []

        try:
            block = pread_all(fd, KNOWN_OFFSET, LENGTH + 2)
        except OSError as e:
            say("read error at offset %d: %s" % (KNOWN_OFFSET, e.strerror))
            block = b""
        what = classify(block) if len(block) >= LENGTH else None
        if what == "original" and block[LENGTH:] == XCOFF:
            say("found the original header at offset %d (Rhapsody 1.2v3 disk layout)" % KNOWN_OFFSET)
            found = KNOWN_OFFSET
        elif what and what != "original":
            say("found the %s at offset %d" % (what, KNOWN_OFFSET))
            patched.append((KNOWN_OFFSET, what))
            if not args.scan:
                say("error: %s." % PATCHED_ADVICE)
                say("(use --scan to search the rest of the source for an original copy)")
                return 3

        if found is None:
            span = min(x for x in (size, args.scan_limit) if x is not None) \
                if (size, args.scan_limit) != (None, None) else None
            if not patched:
                say("no original header at offset %d" % KNOWN_OFFSET)
            say("scanning %s for %s ..." % (fmt(span) if span else "the source", MAGIC.decode()))
            try:
                found, more = scan(fd, size, args.scan_limit)
            except KeyboardInterrupt:
                say("interrupted; nothing written")
                return 1
            patched += [p for p in more if p not in patched]

        if found is None:
            if patched:
                say("error: %s." % PATCHED_ADVICE)
                return 3
            say("error: Apple's original BootX header (MD5 %s) was not found in %s; nothing written."
                % (ORIG_MD5, args.source))
            return 1

        header = pread_all(fd, found, LENGTH)
    finally:
        os.close(fd)

    if len(header) != LENGTH or hashlib.md5(header).hexdigest() != ORIG_MD5:
        say("error: re-read of the header at offset %d does not match; nothing written" % found)
        return 1
    write_out(args.output, header)
    print("wrote %s (%d bytes, MD5 %s)" % (args.output, LENGTH, ORIG_MD5))
    print("This file is Apple's text: keep it out of git (bootx/ is ignored).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
