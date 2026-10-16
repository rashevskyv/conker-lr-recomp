"""Find a donor port's library hooks in a new XBE by matching function bodies.

Ports share statically linked XDK/CRT code (D3D, DSOUND, XPP, memmove, _ftol2)
byte for byte, apart from relocated addresses. This reads the first N
instructions at each donor VA, masks every 4-byte immediate and displacement
(addresses, rel32 call/jmp targets), and searches the target XBE's executable
sections for the same byte pattern.

    python match_hooks.py donor.xbe target.xbe 0x240240 0x242AF0 ... [-n 24]
    python match_hooks.py --selftest

Output per VA: the unique target VA, or "N matches" / "none". A miss at N
instructions is retried with fewer; the length used is printed. A short match
(< 12) is a guess: read both disassemblies before trusting it.
Needs: pip install capstone
"""
import re
import struct
import sys

from capstone import CS_ARCH_X86, CS_MODE_32, Cs


def xbe_sections(data):
    """[(va, raw_offset, raw_size, executable)] from an XBE image header."""
    base, = struct.unpack_from("<I", data, 0x104)
    count, hdr_va = struct.unpack_from("<II", data, 0x11C)
    off = hdr_va - base
    out = []
    for i in range(count):
        flags, va, _vsize, raw, rsize = struct.unpack_from("<5I", data, off + i * 56)
        out.append((va, raw, rsize, bool(flags & 4)))
    return out


def va_to_off(secs, va):
    for sva, raw, size, _ in secs:
        if sva <= va < sva + size:
            return raw + va - sva
    raise ValueError("VA 0x%X is not in any section" % va)


def signature(code, va, n):
    """Regex of the first n instructions with 4-byte imm/disp fields masked."""
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    parts, got = [], 0
    for ins in md.disasm(code, va):
        mask = set()
        if ins.disp_size == 4:
            mask.update(range(ins.disp_offset, ins.disp_offset + 4))
        if ins.imm_size == 4:
            mask.update(range(ins.imm_offset, ins.imm_offset + 4))
        for j, b in enumerate(ins.bytes):
            parts.append(b"." if j in mask else re.escape(bytes([b])))
        got += 1
        if got == n or ins.mnemonic in ("ret", "jmp", "int3"):
            break
    return re.compile(b"".join(parts), re.DOTALL), got


def find(sig, data, secs):
    hits = []
    for sva, raw, size, ex in secs:
        if ex:
            hits += [sva + m.start() - raw for m in sig.finditer(data, raw, raw + size)]
    return hits


def match(donor, target, va, n):
    dsecs, tsecs = xbe_sections(donor), xbe_sections(target)
    off = va_to_off(dsecs, va)
    for k in (n, 16, 12, 8):
        if k > n:
            continue
        sig, used = signature(donor[off:off + 16 * k], va, k)
        hits = find(sig, target, tsecs)
        if len(hits) == 1 or (hits and k == 8):
            return hits, used
    return hits, used


def _fake_xbe(code, va):
    """Minimal XBE: header at base 0x10000, one executable section at va."""
    img = bytearray(0x1000)
    struct.pack_into("<I", img, 0x104, 0x10000)
    struct.pack_into("<II", img, 0x11C, 1, 0x10200)
    struct.pack_into("<5I", img, 0x200, 4, va, len(code), 0x1000, len(code))
    return bytes(img + code)


def selftest():
    # mov eax,[0x0024C9D8]; mov ecx,[eax+0x30]; call rel32; push 8; ret 8
    body = lambda glob, rel: (b"\xA1" + struct.pack("<I", glob) + b"\x8B\x48\x30"
                              + b"\xE8" + struct.pack("<i", rel) + b"\x6A\x08\xC2\x08\x00")
    donor = _fake_xbe(b"\x90" * 16 + body(0x0024C9D8, 0x100), 0x240000)
    other = body(0x00368118, -0x2000)
    target = _fake_xbe(b"\xCC" * 40 + other + b"\xCC" * 8, 0x35A000)
    hits, used = match(donor, target, 0x240010, 24)
    assert hits == [0x35A000 + 40], hits
    assert used == 5, used
    # a different small immediate must not match
    wrong = _fake_xbe(other.replace(b"\x6A\x08", b"\x6A\x04"), 0x35A000)
    assert match(donor, wrong, 0x240010, 24)[0] == [], "matched a different body"
    print("selftest ok")


def main(argv):
    if argv[1:] == ["--selftest"]:
        return selftest()
    n = 24
    if "-n" in argv:
        i = argv.index("-n")
        n = int(argv[i + 1])
        del argv[i:i + 2]
    donor, target = open(argv[1], "rb").read(), open(argv[2], "rb").read()
    for a in argv[3:]:
        va = int(a, 16)
        hits, used = match(donor, target, va, n)
        res = ("0x%08X" % hits[0]) if len(hits) == 1 else ("%d matches" % len(hits) if hits else "none")
        print("0x%08X -> %s  (%d instructions)" % (va, res, used))


if __name__ == "__main__":
    main(sys.argv)
