#!/usr/bin/env python3
"""apk_compare.py SIGNED.apk UNSIGNED.apk: is a published APK the one this source builds?

Signing adds a block of its own before the ZIP's central directory, up to three files in META-INF, and zeros that align the files. This
accounts for every byte of both APKs: the same files in the same order with the same compressed bytes, and beside them nothing but that.
SAME, exit 0: the publisher added a signature and no more. DIFFERENT, exit 1, with what differs."""
import hashlib
import re
import struct
import sys

SIGNATURE = re.compile(r"META-INF/(MANIFEST\.MF|[\w-]+\.(SF|RSA|EC|DSA))")


def padding(extra):
    """Is an extra field only what zipalign and apksigner put there: zeros, or the alignment record 0xd935?"""
    if extra[:2] == b"\x35\xd9" and len(extra) >= 6:
        n, = struct.unpack_from("<H", extra, 2)
        extra = extra[6:4 + n] + extra[4 + n:]
    return not extra.strip(b"\0")


def read(path):
    """{name: facts with the compressed bytes}, in the file's order; stops at any byte that has no business there."""
    data = open(path, "rb").read()

    def need(value, what):
        if not value:
            raise SystemExit(f"{path}: {what}")
    end = len(data) - 22
    need(data[end:end + 4] == b"PK\x05\x06" and data[end + 4:end + 8] == bytes(4) and data[-2:] == b"\0\0", "its end is not a plain ZIP's")
    count, count2, size, directory = struct.unpack_from("<HHII", data, end + 8)
    need(count == count2 and directory + size == end, "there is something between the directory and the end")
    files, at = [], directory
    for _ in range(count):
        need(data[at:at + 4] == b"PK\x01\x02", "its directory is damaged")
        f = struct.unpack_from("<HHHHHHIIIHHHHHII", data, at + 4)
        name = data[at + 46:at + 46 + f[9]].decode()
        need(f[11] == 0 and padding(data[at + 46 + f[9]:at + 46 + f[9] + f[10]]), f"{name}: something is beside it in the directory")
        files.append((f[15], name, f))
        at += 46 + f[9] + f[10]
    need(at == end, "its directory is longer than it says")
    stop = directory
    if data[directory - 16:directory] == b"APK Sig Block 42":
        n, = struct.unpack_from("<Q", data, directory - 24)
        stop = directory - n - 8
        need(0 < stop and struct.unpack_from("<Q", data, stop)[0] == n, "its signing block is damaged")
    out, at = {}, 0
    for offset, name, f in sorted(files):
        need(not data[at:offset].strip(b"\0"), f"something is hidden before {name}")
        g = struct.unpack_from("<HHHHHIIIHH", data, offset + 4)
        need(data[offset:offset + 4] == b"PK\x03\x04" and data[offset + 30:offset + 30 + g[8]].decode() == name and g[1:8] == f[2:9] and name not in out,
             f"{name}: its two headers differ")
        need(padding(data[offset + 30 + g[8]:offset + 30 + g[8] + g[9]]), f"{name}: something is beside it")
        start = offset + 30 + g[8] + g[9]
        at = start + g[6]
        out[name] = (f[0], *g[1:8], f[12:15], data[start:at])
    need(not data[at:stop].strip(b"\0"), "something is hidden after the last file")
    return out


def main():
    one, two = (read(p) for p in sys.argv[1:3])
    signature = [n for n in one if SIGNATURE.fullmatch(n)]
    one = {n: v for n, v in one.items() if n not in signature}
    for path, files in zip(sys.argv[1:3], (one, two)):
        h = hashlib.sha256()
        for n, v in files.items():
            h.update(n.encode() + b"\0" + repr(v[:-1]).encode() + b"\0" + hashlib.sha256(v[-1]).digest())
        print(h.hexdigest(), "", path, f"({len(files)} files without the signature)")
    if list(one.items()) == list(two.items()):
        print("SAME" + (f": beside the signature ({', '.join(signature)})" if signature else ""))
        return 0
    for n in sorted(one.keys() | two.keys()):
        if one.get(n) != two.get(n):
            print("  " + n + (": only in the first" if n not in two else ": only in the second" if n not in one else ": differs"))
    if one == two:
        print("  the same files in another order")
    print("DIFFERENT")
    return 1


if __name__ == "__main__":
    sys.exit(main() if len(sys.argv) == 3 else __doc__)
