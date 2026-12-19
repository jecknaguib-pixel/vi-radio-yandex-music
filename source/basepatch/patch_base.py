#!/usr/bin/env python3
"""Add the media-session resume and volume-ordering fixes to the base yandex_radio.asi v0.1.5.

The patch:
  * injects a jump at RVA 0x326F5, before the link thread waits for the
    Yandex Music Windows media session;
  * appends a small executable section ".patch" at RVA 0x291000;
  * sends the base mod's own background play/pause command once per state
    transition;
  * before the "play" background command, calls the base's own inject function
    (RVA 0x132B0) with the arguments the link loop passes a few instructions
    later, so Yandex Music's own volume is lowered before playback is resumed
    (the base loop would lower it after the play command, which caused the
    loud start when the game picked the audio up late).

It accepts only the exact original v0.1.5 binary and verifies the resulting
SHA-256. The patched file keeps the version string "(Yandex Music v0.1.5)",
so the existing pad companion continues to accept it.

Usage:
    python source/basepatch/patch_base.py --src original/yandex_radio.asi --out build/yandex_radio.asi

The original v0.1.5 binary can be extracted from the r2 release archive or the
v0.1.5-r2 tag.
"""
from __future__ import annotations

import argparse
import hashlib
import struct
from pathlib import Path

ORIGINAL_SHA256 = "EDE03BA8C10260523158DFD290AE233DFD2972B7DD560480A8CE65C47E21AAC5"
PATCHED_SHA256 = "44FEC5A1D85885FC3CC77FC47E26071A69D62B519754000A7D62197AAC9C10FB"

NEW_RVA = 0x291000
INJECT_RVA = 0x326F5
BACK_RVA = 0x326FB
BG_RVA = 0x497F0
LOWER_RVA = 0x132B0          # inject(rcx=&state, dl=enable, r8b=radio_on, r9d=ours_playing)
FLAG_ENABLE_RVA = 0x288A6C   # byte: inject/feeding enabled
FLAG_PLAY_OFF = 0x200
FLAG_PAUSE_OFF = 0x201
SEC_SIZE = 0x400
FILE_ALIGN = 0x200
SEC_ALIGN = 0x1000


class Asm:
    def __init__(self) -> None:
        self.code = bytearray()
        self.labels: dict[str, int] = {}
        self.fixups: list[tuple[int, str, object]] = []  # (offset_of_rel32, kind, target)

    def emit(self, data: bytes) -> None:
        self.code.extend(data)

    def label(self, name: str) -> None:
        self.labels[name] = len(self.code)

    def rel32_label(self, prefix: bytes, label: str) -> None:
        self.emit(prefix)
        off = len(self.code)
        self.emit(b"\0\0\0\0")
        self.fixups.append((off, "label", label))

    def rel32_abs(self, prefix: bytes, target_rva: int) -> None:
        self.emit(prefix)
        off = len(self.code)
        self.emit(b"\0\0\0\0")
        self.fixups.append((off, "abs", target_rva))

    def rip32(self, prefix: bytes, target_off: int, trailing: int = 0) -> None:
        self.emit(prefix)
        off = len(self.code)
        self.emit(b"\0\0\0\0")
        self.fixups.append((off, "rip", (target_off, trailing)))


def build(src_path: Path, out_path: Path) -> None:
    if not src_path.is_file():
        raise SystemExit(f"source file not found: {src_path}")

    b = bytearray(src_path.read_bytes())
    src_hash = hashlib.sha256(b).hexdigest().upper()
    if src_hash != ORIGINAL_SHA256:
        raise SystemExit(
            f"unexpected base SHA-256: {src_hash}; expected {ORIGINAL_SHA256}. "
            "Use the original yandex_radio.asi v0.1.5, not an already patched copy."
        )
    print("src size", hex(len(b)), "sha256", src_hash.lower())

    pe = struct.unpack_from("<I", b, 0x3C)[0]
    nsec = struct.unpack_from("<H", b, pe + 6)[0]
    opt = struct.unpack_from("<H", b, pe + 20)[0]
    base = struct.unpack_from("<Q", b, pe + 24 + 24)[0]
    print("pe", hex(pe), "nsec", nsec, "opt", hex(opt), "base", hex(base))

    sec = pe + 24 + opt
    secs = []
    for i in range(nsec):
        o = sec + i * 40
        name = bytes(b[o:o + 8]).rstrip(b"\0").decode("latin1")
        vs, va, rs, rp = struct.unpack_from("<IIII", b, o + 8)
        ch = struct.unpack_from("<I", b, o + 36)[0]
        secs.append((name, va, vs, rp, rs, ch))

    def rva2off(rva: int) -> int | None:
        for name, v, vs, rp, rs, ch in secs:
            if v <= rva < v + max(vs, rs):
                return rp + (rva - v)
        return None

    def va2off(va: int) -> int | None:
        return rva2off(va - base)

    o = va2off(0x1800326F5)
    if o is None:
        raise SystemExit("cannot map the injection RVA")
    orig = bytes(b[o:o + 6])
    if orig != bytes.fromhex("81e3ffffff00"):
        raise SystemExit("unexpected injection bytes: " + orig.hex())
    print("injection bytes ok", orig.hex())

    a = Asm()
    # Save volatile registers and flags. The link function's stack is 16-byte aligned
    # here; 8 qwords + 0x60 bytes keeps it aligned for the call below.
    a.emit(bytes([0x9C]))  # pushfq
    a.emit(bytes([0x50, 0x51, 0x52]))  # push rax, rcx, rdx
    a.emit(bytes([0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53]))  # push r8..r11
    a.emit(bytes([0x48, 0x83, 0xEC, 0x60]))  # sub rsp, 0x60
    for n, off in enumerate([0x00, 0x10, 0x20, 0x30, 0x40, 0x50]):
        a.emit(bytes([0xF3, 0x0F, 0x7F, 0x44 + 8 * n, 0x24, off]))  # movdqu [rsp+off], xmmN

    # Replay the overwritten instruction, then decide on a background command.
    a.emit(bytes([0x81, 0xE3, 0xFF, 0xFF, 0xFF, 0x00]))  # and ebx, 0xffffff
    a.emit(bytes([0xF6, 0xC3, 0x01]))  # test bl, 1
    a.rel32_label(bytes([0x0F, 0x84]), "not_want")  # jz not_want

    # want = true
    a.rip32(bytes([0xC6, 0x05]), FLAG_PAUSE_OFF, 1)  # mov byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.emit(bytes([0x80, 0xBD, 0xBF, 0x05, 0x00, 0x00, 0x00]))  # cmp byte [rbp+0x5bf], 0
    a.rel32_label(bytes([0x0F, 0x85]), "ours_playing")  # jne ours_playing
    a.rip32(bytes([0x80, 0x3D]), FLAG_PLAY_OFF, 1)  # cmp byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.rel32_label(bytes([0x0F, 0x85]), "done")  # jne done
    a.rip32(bytes([0xC6, 0x05]), FLAG_PLAY_OFF, 1)  # mov byte [rip+..], 1
    a.emit(bytes([0x01]))

    # Lower Yandex Music's own volume before the play command is sent.  The
    # base loop calls inject() at 0x32743 with the same arguments (rcx is the
    # link frame's state at rbp+0x580, dl = enabled && want, r8b = rbp[0x5bd],
    # r9d = rbp[0x5bf]); the later call in the same tick hits inject's own
    # guard and returns without lowering twice.
    a.rip32(bytes([0x80, 0x3D]), FLAG_ENABLE_RVA - NEW_RVA, 1)  # cmp byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.rel32_label(bytes([0x0F, 0x84]), "no_lower")  # je no_lower
    a.emit(bytes([0x48, 0x8D, 0x8D, 0x80, 0x05, 0x00, 0x00]))  # lea rcx, [rbp+0x580]
    a.emit(bytes([0xBA, 0x01, 0x00, 0x00, 0x00]))  # mov edx, 1 (enabled && want)
    a.emit(bytes([0x44, 0x0F, 0xB6, 0x85, 0xBD, 0x05, 0x00, 0x00]))  # movzx r8d, byte [rbp+0x5bd]
    a.emit(bytes([0x44, 0x0F, 0xB6, 0x8D, 0xBF, 0x05, 0x00, 0x00]))  # movzx r9d, byte [rbp+0x5bf]
    a.rel32_abs(bytes([0xE8]), LOWER_RVA)  # call inject (lowering)
    a.label("no_lower")
    a.emit(bytes([0x31, 0xC9]))  # xor ecx, ecx
    a.emit(bytes([0xBA, 0x01, 0x00, 0x00, 0x00]))  # mov edx, 1
    a.rel32_abs(bytes([0xE8]), BG_RVA)  # call background command
    a.rel32_label(bytes([0xE9]), "done")  # jmp done

    a.label("ours_playing")
    a.rip32(bytes([0xC6, 0x05]), FLAG_PLAY_OFF, 1)  # mov byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.rel32_label(bytes([0xE9]), "done")

    a.label("not_want")
    a.rip32(bytes([0xC6, 0x05]), FLAG_PLAY_OFF, 1)  # mov byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.emit(bytes([0x80, 0xBD, 0xBF, 0x05, 0x00, 0x00, 0x00]))  # cmp byte [rbp+0x5bf], 0
    a.rel32_label(bytes([0x0F, 0x84]), "done")  # je done
    a.rip32(bytes([0x80, 0x3D]), FLAG_PAUSE_OFF, 1)  # cmp byte [rip+..], 0
    a.emit(bytes([0x00]))
    a.rel32_label(bytes([0x0F, 0x85]), "done")  # jne done
    a.rip32(bytes([0xC6, 0x05]), FLAG_PAUSE_OFF, 1)  # mov byte [rip+..], 1
    a.emit(bytes([0x01]))
    a.emit(bytes([0xB9, 0x01, 0x00, 0x00, 0x00]))  # mov ecx, 1
    a.emit(bytes([0xBA, 0x01, 0x00, 0x00, 0x00]))  # mov edx, 1
    a.rel32_abs(bytes([0xE8]), BG_RVA)  # call background command

    a.label("done")
    for n, off in enumerate([0x00, 0x10, 0x20, 0x30, 0x40, 0x50]):
        a.emit(bytes([0xF3, 0x0F, 0x6F, 0x44 + 8 * n, 0x24, off]))  # movdqu xmmN, [rsp+off]
    a.emit(bytes([0x48, 0x83, 0xC4, 0x60]))  # add rsp, 0x60
    a.emit(bytes([0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58]))
    a.emit(bytes([0x9D]))  # popfq
    a.rel32_abs(bytes([0xE9]), BACK_RVA)  # jmp back

    for off, kind, target in a.fixups:
        end_off = off
        if kind == "label":
            t = NEW_RVA + a.labels[target]
        elif kind == "abs":
            t = target
        elif kind == "rip":
            target_off, trailing = target
            t = NEW_RVA + target_off
            end_off = off + trailing
        else:
            raise ValueError(kind)
        disp = t - (NEW_RVA + end_off + 4)
        if not (-0x80000000 <= disp <= 0x7FFFFFFF):
            raise ValueError("rel32 out of range")
        struct.pack_into("<i", a.code, off, disp)

    print("code len", hex(len(a.code)), "flags", hex(FLAG_PLAY_OFF), hex(FLAG_PAUSE_OFF))
    if len(a.code) >= FLAG_PLAY_OFF:
        raise SystemExit("code overlaps flags")

    section = bytearray(SEC_SIZE)
    section[:len(a.code)] = a.code
    # play_sent / pause_sent live at FLAG_PLAY_OFF / FLAG_PAUSE_OFF and start at 0.

    if len(b) % FILE_ALIGN:
        b.extend(b"\0" * (FILE_ALIGN - len(b) % FILE_ALIGN))
    new_raw = len(b)
    b.extend(section)

    if sec + nsec * 40 + 40 > 0x400:
        raise SystemExit("no room for a new section header")
    hdr = bytearray(40)
    hdr[0:8] = b".patch\0\0"
    struct.pack_into("<I", hdr, 8, SEC_SIZE)  # VirtualSize
    struct.pack_into("<I", hdr, 12, NEW_RVA)  # VirtualAddress
    struct.pack_into("<I", hdr, 16, SEC_SIZE)  # SizeOfRawData
    struct.pack_into("<I", hdr, 20, new_raw)  # PointerToRawData
    struct.pack_into("<I", hdr, 32, 0)  # PointerToRelocations
    struct.pack_into("<I", hdr, 36, 0xE0000020)  # code | execute | read | write
    b[sec + nsec * 40:sec + nsec * 40 + 40] = hdr

    struct.pack_into("<H", b, pe + 6, nsec + 1)
    new_size_image = (NEW_RVA + SEC_SIZE + SEC_ALIGN - 1) & ~(SEC_ALIGN - 1)
    struct.pack_into("<I", b, pe + 24 + 56, new_size_image)
    print("new raw", hex(new_raw), "new file size", hex(len(b)), "new SizeOfImage", hex(new_size_image))

    jmp = bytes([0xE9]) + struct.pack("<i", NEW_RVA - (INJECT_RVA + 5)) + bytes([0x90])
    b[o:o + 6] = jmp
    print("inject jmp", jmp.hex())

    patched_hash = hashlib.sha256(b).hexdigest().upper()
    if patched_hash != PATCHED_SHA256:
        raise SystemExit(
            f"internal error: patched SHA-256 {patched_hash} does not match {PATCHED_SHA256}"
        )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(b)
    print("written", out_path, "sha256", patched_hash.lower())


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--src", required=True, type=Path, help="original yandex_radio.asi v0.1.5")
    parser.add_argument("--out", required=True, type=Path, help="patched output file")
    args = parser.parse_args()

    if args.src.resolve() == args.out.resolve():
        raise SystemExit("--out must differ from --src")
    build(args.src, args.out)


if __name__ == "__main__":
    main()
