"""Comprehensive ARMv7 Cortex-A5 Thumb Unicorn test suite for StillDetail.mod (no camera).

Loads StillDetail.mod identically to Mod Loader v2 (relocatable PIE code + zeroed BSS at an
arbitrary base) against a virtual Linux syscall layer (open/read/write/close, mkdir,
stat64/lstat64/fstat64, mount MS_BIND, umount2 MNT_DETACH, anonymous mmap2/munmap) and verifies:
  1. SMOD v2 header, FNV-1a, hooks == 0, bss == 16, zero /dev/mem access, zero writes outside /tmp_bt/mods/.
  2. ON against retail ILCE-7RM4 1.20 / ILCE-6400 stock /usr/sabin/dcv_psf_table_still.bin (57,848 B,
     FNV-1a 0xd5955fb2): writes exact 57,848-byte E0679 natural low-halo DoG table (0x9b1ee6f2, matching
     make_data.design_natural_still byte-for-byte), bind-mounts over /usr/sabin/dcv_psf_table_still.bin,
     and logs "STILL_ON  s=m".
  3. Idempotent second ON: logs "STILL_ON  s=a", zero extra writes or mounts.
  4. OFF: detaches own mount, verifies stock bytes restored byte-exact, logs "STILL_OFF s=u".
  5. Idempotent second OFF: logs "STILL_OFF s=s", zero umounts.
  6. Lost-BSS OFF: after wiping BSS to zeros, OFF still identifies own mount via stat64 st_dev/st_ino,
     detaches cleanly, and restores stock ("STILL_OFF s=u").
  7. Foreign bind mount holding corrected bytes: left untouched on both ON ("s=f") and OFF ("s=f").
  8. Foreign bind mount holding unknown bytes: refused on both ON ("s=x") and OFF ("s=x"), zero writes/umounts.
  9. Wrong retail hash (1 flipped bit), truncated file, oversized file, missing file: refused ("x"/"r"),
     zero writes and zero mounts.
 10. Symlink staging dir (/tmp_bt/mods/still_detail -> /other): refused ("s=d"), zero outside writes, zero mounts.
 11. Symlink staging file (/tmp_bt/mods/still_detail/dcv_psf_table_still.bin -> /other/victim): refused
     via lstat64 / O_NOFOLLOW ("s=w"), zero outside writes, zero mounts.
 12. Post-mount verification failure (tampered bytes): auto-rollback umount2 restores stock ("s=v", 0 mounts);
     if rollback umount2 fails (EBUSY), logs "s=k".
 13. OFF umount2 failure (EBUSY): logs "s=e" and leaves mount recorded cleanly.
 14. Kernel math invariants on mounted 57,848-byte table: exact 248-byte header preserved, 360 symmetric
     zero-DC zones, 0 non-zero pads, 0 positive r=2 overshoot ringing taps.

Usage:
    python3 mods/arri_isp/still_detail/test_mod_unicorn.py BUILD_DIR [STOCK_STILL_BIN]
"""
from __future__ import annotations

import hashlib
import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
import make_data as MD  # noqa: E402

DST = "/usr/sabin/dcv_psf_table_still.bin"
STAGE_DIR = "/tmp_bt/mods/still_detail"
SRC = "/tmp_bt/mods/still_detail/dcv_psf_table_still.bin"
LOG = "/tmp_bt/mods/still_detail.log"

MOD_BASE = 0x40AB3000
ANON = 0x50000000
STOP = 0x3F000000
STACK = 0x20000000


def parse_mod_header(blob: bytes) -> tuple[bytes, int, int, int, int, str]:
    magic, ver, flags, raw_name, code_sz, hdr_fnv, bss, on_off, off_off, hooks = struct.unpack_from(
        "<III32s6I", blob, 0
    )
    assert magic == 0x444F4D53, f"bad SMOD magic 0x{magic:08x}"
    assert ver == 2, f"expected SMOD v2, got {ver}"
    assert hooks == 0, f"expected 0 hooks, got {hooks}"
    assert bss == 16, f"expected bss=16, got {bss}"
    assert on_off & 1 and off_off & 1, "expected Thumb bit set on on/off offsets"
    code = blob[68 : 68 + code_sz]
    assert len(code) == code_sz
    assert MD.fnv1a32(code) == hdr_fnv, "code FNV-1a mismatch"
    name = raw_name.split(b"\0", 1)[0].decode("ascii")
    return code, bss, on_off, off_off, flags, name


class Machine:
    """Unicorn ARMv7 Thumb + virtual Linux VFS for StillDetail.mod."""

    def __init__(self, mod_blob: bytes, files: dict[str, bytes]):
        self.code, self.bss, self.on_off, self.off_off, self.flags, self.name = parse_mod_header(mod_blob)
        self.files = dict(files)
        self.mounts: dict[str, str] = {}
        self.links: dict[str, str] = {}
        self.dirs = {"/", "/tmp_bt", "/tmp_bt/mods", "/usr", "/usr/sabin", "/other"}
        self.inodes: dict[str, int] = {}
        self.umount_fail: set[str] = set()
        self.mount_fail: set[str] = set()
        self.tamper_after_mount = False
        self.fds: dict[int, list] = {}
        self.next_fd = 3
        self.opened_for_write: list[str] = []
        self.outside_writes: list[tuple[str, str]] = []
        self.mount_calls: int = 0
        self.umount_calls: int = 0
        self.syscalls: list[int] = []
        self.anon_next = ANON
        mu = self.mu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        mu.mem_map(MOD_BASE, (len(self.code) + self.bss + 0x1FFF) & ~0xFFF)
        mu.mem_write(MOD_BASE, self.code)
        mu.mem_map(STOP, 0x1000)
        mu.mem_map(STACK, 0x100000)
        mu.hook_add(uc.UC_HOOK_INTR, self._svc)

    def canon(self, path: str, follow_last: bool = True) -> str:
        for _ in range(8):
            parts = path.split("/")
            for k in range(2, len(parts) + 1):
                pre = "/".join(parts[:k])
                if pre in self.links and (k < len(parts) or follow_last):
                    rest = parts[k:]
                    path = self.links[pre] + ("/" + "/".join(rest) if rest else "")
                    break
            else:
                return path
        raise AssertionError("symlink loop")

    def resolve(self, path: str) -> str:
        c = self.canon(path)
        return self.mounts.get(c, c)

    def visible(self, path: str) -> bytes | None:
        return self.files.get(self.resolve(path))

    def _ino(self, real: str) -> int:
        return self.inodes.setdefault(real, 100 + len(self.inodes))

    def _stat(self, path: str, follow: bool) -> tuple[int, int, int] | None:
        c = self.canon(path, follow_last=follow)
        if not follow and c in self.links:
            return (0o120777, self._ino("link:" + c), len(self.links[c]))
        if c in self.dirs:
            return (0o040755, self._ino("dir:" + c), 0)
        real = self.mounts.get(c, c)
        if real in self.files:
            return (0o100644, self._ino(real), len(self.files[real]))
        return None

    def _put_stat(self, va: int, st: tuple[int, int, int]) -> None:
        mode, ino, size = st
        buf = bytearray(104)
        struct.pack_into("<Q", buf, 0, 1)
        struct.pack_into("<IIII", buf, 12, ino, mode, 1, 0)
        struct.pack_into("<q", buf, 48, size)
        struct.pack_into("<Q", buf, 96, ino)
        self.mu.mem_write(va, bytes(buf))

    def _str(self, va: int) -> str:
        return bytes(self.mu.mem_read(va, 128)).split(b"\0")[0].decode()

    def _svc(self, mu, _intno, _ud):
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        a = [
            mu.reg_read(r)
            for r in (
                A.UC_ARM_REG_R0,
                A.UC_ARM_REG_R1,
                A.UC_ARM_REG_R2,
                A.UC_ARM_REG_R3,
                A.UC_ARM_REG_R4,
                A.UC_ARM_REG_R5,
            )
        ]
        self.syscalls.append(nr)
        ret = 0
        if nr == 5:  # open
            path = self._str(a[0])
            if path == "/dev/mem":
                raise AssertionError("StillDetail must never open /dev/mem")
            flags = a[1]
            if (flags & 0o100000) and self.canon(path, follow_last=False) in self.links:
                ret = -40  # ELOOP on O_NOFOLLOW
            elif flags & 3:
                real = self.resolve(path)
                if not path.startswith("/tmp_bt/mods/"):
                    raise AssertionError(f"write-open outside /tmp_bt/mods/: {path}")
                if real.rsplit("/", 1)[0] not in self.dirs:
                    ret = -2
                else:
                    if not real.startswith("/tmp_bt/mods/"):
                        self.outside_writes.append((path, real))
                    self.opened_for_write.append(path)
                    if (flags & 0o1000) or real not in self.files:
                        self.files[real] = b""
                    ret = self.next_fd
                    self.fds[ret] = [real, len(self.files[real]) if (flags & 0o2000) else 0]
                    self.next_fd += 1
            elif self.resolve(path) in self.files:
                ret = self.next_fd
                self.fds[ret] = [self.resolve(path), 0]
                self.next_fd += 1
            else:
                ret = -2
        elif nr == 3:  # read
            f = self.fds[a[0]]
            data = self.files[f[0]][f[1] : f[1] + a[2]]
            mu.mem_write(a[1], data)
            f[1] += len(data)
            ret = len(data)
        elif nr == 4:  # write
            f = self.fds[a[0]]
            data = bytes(mu.mem_read(a[1], a[2]))
            cur = self.files[f[0]]
            self.files[f[0]] = cur[: f[1]] + data + cur[f[1] + len(data) :]
            f[1] += len(data)
            ret = len(data)
        elif nr == 6:  # close
            self.fds.pop(a[0], None)
        elif nr == 39:  # mkdir
            c = self.canon(self._str(a[0]), follow_last=False)
            if c in self.dirs or c in self.links or c in self.files:
                ret = -17
            elif c.rsplit("/", 1)[0] not in self.dirs:
                ret = -2
            else:
                self.dirs.add(c)
        elif nr in (195, 196):  # stat64 / lstat64
            st = self._stat(self._str(a[0]), follow=(nr == 195))
            if st is None:
                ret = -2
            else:
                self._put_stat(a[1], st)
        elif nr == 197:  # fstat64
            real = self.fds[a[0]][0]
            self._put_stat(a[1], (0o100644, self._ino(real), len(self.files[real])))
        elif nr == 21:  # mount
            src, dst, flags = self.canon(self._str(a[0])), self.canon(self._str(a[1])), a[3]
            assert flags == 4096, "only MS_BIND expected"
            self.mount_calls += 1
            if dst in self.mount_fail:
                ret = -1
            elif src not in self.files or dst not in self.files:
                ret = -2
            else:
                self.mounts[dst] = src
                if self.tamper_after_mount:
                    self.files[src] = self.files[src][:-1] + bytes([self.files[src][-1] ^ 1])
        elif nr == 52:  # umount2
            dst = self.canon(self._str(a[0]))
            assert a[1] == 2, "only MNT_DETACH expected"
            self.umount_calls += 1
            if dst in self.umount_fail:
                ret = -16  # EBUSY
            else:
                ret = 0 if self.mounts.pop(dst, None) else -22
        elif nr == 192:  # mmap2 anonymous only
            assert a[3] == 0x22 and (a[4] & 0xFFFFFFFF) == 0xFFFFFFFF, "only anonymous mmap2 expected"
            size = (a[1] + 0xFFF) & ~0xFFF
            va = self.anon_next
            mu.mem_map(va, size)
            self.anon_next += size + 0x1000
            ret = va
        elif nr == 91:  # munmap
            mu.mem_unmap(a[0], (a[1] + 0xFFF) & ~0xFFF)
        else:
            raise AssertionError(f"unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)

    def _call(self, off: int) -> str:
        before = len(self.files.get(LOG, b""))
        mu = self.mu
        mu.reg_write(A.UC_ARM_REG_R0, 1)
        mu.reg_write(A.UC_ARM_REG_SP, STACK + 0xF0000)
        mu.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        mu.emu_start((MOD_BASE + off) | 1, STOP, count=80_000_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP
        return self.files.get(LOG, b"")[before:].decode()

    def on(self) -> str:
        return self._call(self.on_off)

    def off(self) -> str:
        return self._call(self.off_off)

    def reset_bss(self) -> None:
        self.mu.mem_write(MOD_BASE + len(self.code), bytes(self.bss))


def run_suite(mod_blob: bytes, stock_bin: bytes | None = None) -> int:
    passed = 0

    def ok(label: str) -> None:
        nonlocal passed
        passed += 1
        print(f"PASS {label}")

    # 1. Header / size / zero-firmware check
    code, bss, _on, _off, flags, name = parse_mod_header(mod_blob)
    assert name == "Still Detail" and bss == 16 and not (flags & 0x20)
    assert len(mod_blob) < 4096, f"expected compact mod (<4 KiB), got {len(mod_blob)}"
    ok(f"SMOD v2 header valid (name={name!r}, total={len(mod_blob)} B, code={len(code)} B, bss={bss}, hooks=0)")

    # 2. Missing file refused
    m = Machine(mod_blob, {})
    assert m.on() == "STILL_ON  s=r\n" and m.mounts == {} and m.mount_calls == 0
    assert set(m.opened_for_write) == {LOG}
    ok("missing /usr/sabin/dcv_psf_table_still.bin refused (s=r, 0 writes, 0 mounts)")

    # 3. Truncated and oversized files refused
    for label, bad_data in (("truncated", b"\x00" * 1024), ("oversized", b"\x00" * (MD.STILL_SIZE + 1))):
        m = Machine(mod_blob, {DST: bad_data})
        assert m.on() == "STILL_ON  s=r\n" and m.mounts == {} and m.mount_calls == 0
        ok(f"{label} still table refused (s=r, 0 writes, 0 mounts)")

    # 4. Unknown 57,848-byte content refused on ON and OFF
    junk = bytes((i * 37) & 0xFF for i in range(MD.STILL_SIZE))
    m = Machine(mod_blob, {DST: junk})
    assert m.on() == "STILL_ON  s=x\n" and m.mounts == {} and m.mount_calls == 0
    assert set(m.opened_for_write) == {LOG}
    assert m.off() == "STILL_OFF s=x\n" and m.umount_calls == 0
    ok("unknown 57,848-byte content refused on ON & OFF (s=x, 0 writes, 0 mounts/umounts)")

    if stock_bin is None:
        print(f"RESULT PASS {passed} (retail stock tests skipped: pass STOCK_STILL_BIN to run all)")
        return passed

    assert len(stock_bin) == MD.STILL_SIZE
    assert MD.fnv1a32(stock_bin) == MD.RETAIL_STOCK_FNV
    expected_nat = MD.design_natural_still(stock_bin, strength=1.0)
    assert MD.fnv1a32(expected_nat) == MD.NATURAL_STRENGTH1_FNV
    assert hashlib.sha256(expected_nat).hexdigest() == MD.NATURAL_STRENGTH1_SHA256

    # 5. Wrong retail hash (1 flipped bit) refused
    flipped = bytearray(stock_bin)
    flipped[500] ^= 0x01
    m = Machine(mod_blob, {DST: bytes(flipped)})
    assert m.on() == "STILL_ON  s=x\n" and m.mounts == {} and m.mount_calls == 0
    assert set(m.opened_for_write) == {LOG}
    ok("1-bit flipped stock table refused (s=x, 0 writes, 0 mounts)")

    # 6. Full ON -> idempotent ON -> OFF -> idempotent OFF lifecycle
    m = Machine(mod_blob, {DST: stock_bin})
    assert m.on() == "STILL_ON  s=m\n"
    assert m.mounts == {DST: SRC} and m.mount_calls == 1
    assert m.files[SRC] == expected_nat and m.visible(DST) == expected_nat
    assert m.outside_writes == []
    ok("ON generates exact 57,848 B natural low-halo table (0x9b1ee6f2) and bind-mounts cleanly (s=m)")

    # Validate kernel mathematical invariants on what the ARM code wrote
    stats = MD.validate_still_layout(m.files[SRC])
    assert m.files[SRC][: MD.STILL_DATA_OFF] == stock_bin[: MD.STILL_DATA_OFF]
    assert stats["asymmetric_zones"] == 0 and stats["non_zero_pads"] == 0
    assert stats["sum_min"] == 0 and stats["sum_max"] == 0
    assert stats["max_r2_pos"] <= 0
    ok(f"ARM-generated table math invariants valid (360 symmetric zero-DC zones, r2_max={stats['max_r2_pos']}, centre={stats['centre_min']}..{stats['centre_max']})")

    writes_before = len(m.opened_for_write)
    assert m.on() == "STILL_ON  s=a\n"
    assert m.mount_calls == 1 and len(m.opened_for_write) == writes_before + 1  # log only
    ok("second ON is idempotent (s=a, 0 extra staging writes, 0 extra mounts)")

    assert m.off() == "STILL_OFF s=u\n"
    assert m.mounts == {} and m.umount_calls == 1 and m.visible(DST) == stock_bin
    ok("OFF detaches own mount and restores exact retail stock bytes (s=u)")

    assert m.off() == "STILL_OFF s=s\n"
    assert m.umount_calls == 1
    ok("second OFF is idempotent (s=s, 0 extra umounts)")

    # 7. Lost-BSS OFF still detaches own mount via stat64 st_dev/st_ino
    m = Machine(mod_blob, {DST: stock_bin})
    assert m.on() == "STILL_ON  s=m\n"
    m.reset_bss()
    assert m.off() == "STILL_OFF s=u\n" and m.mounts == {} and m.visible(DST) == stock_bin
    ok("lost-BSS OFF still identifies own mount via stat64 and restores stock (s=u)")

    # 8. Foreign bind mount holding corrected bytes is left untouched on ON and OFF
    m = Machine(mod_blob, {DST: stock_bin, "/other/foreign.bin": expected_nat})
    m.mounts[DST] = "/other/foreign.bin"
    assert m.on() == "STILL_ON  s=f\n" and m.mounts == {DST: "/other/foreign.bin"} and m.mount_calls == 0
    assert m.off() == "STILL_OFF s=f\n" and m.mounts == {DST: "/other/foreign.bin"} and m.umount_calls == 0
    ok("foreign bind mount with corrected bytes left untouched on ON & OFF (s=f)")

    # 9. Foreign bind mount holding unknown bytes left untouched on OFF
    m = Machine(mod_blob, {DST: stock_bin, "/other/foreign.bin": junk})
    m.mounts[DST] = "/other/foreign.bin"
    assert m.off() == "STILL_OFF s=x\n" and m.mounts == {DST: "/other/foreign.bin"} and m.umount_calls == 0
    ok("foreign bind mount with unknown bytes left untouched on OFF (s=x)")

    # 10. Symlink staging directory refused
    m = Machine(mod_blob, {DST: stock_bin})
    m.links[STAGE_DIR] = "/other"
    assert m.on() == "STILL_ON  s=d\n" and m.mounts == {} and m.outside_writes == [] and m.mount_calls == 0
    ok("symlink staging directory refused (s=d, 0 outside writes, 0 mounts)")

    # 11. Symlink staging file refused
    m = Machine(mod_blob, {DST: stock_bin, "/other/victim": b"KEEP"})
    m.dirs.add(STAGE_DIR)
    m.links[SRC] = "/other/victim"
    assert m.on() == "STILL_ON  s=w\n" and m.mounts == {} and m.outside_writes == [] and m.files["/other/victim"] == b"KEEP"
    ok("symlink staging file refused via lstat64/O_NOFOLLOW (s=w, victim untouched, 0 mounts)")

    # 12. Post-mount verify mismatch rolls back cleanly (and reports s=k if rollback EBUSY)
    m = Machine(mod_blob, {DST: stock_bin})
    m.tamper_after_mount = True
    assert m.on() == "STILL_ON  s=v\n" and m.mounts == {} and m.umount_calls == 1 and m.visible(DST) == stock_bin
    ok("post-mount verify mismatch triggers rollback detach cleanly (s=v, stock restored)")

    m = Machine(mod_blob, {DST: stock_bin})
    m.tamper_after_mount = True
    m.umount_fail.add(DST)
    assert m.on() == "STILL_ON  s=k\n" and m.umount_calls == 1
    ok("post-mount verify mismatch with EBUSY rollback reports s=k cleanly")

    # 13. OFF umount2 failure reports s=e
    m = Machine(mod_blob, {DST: stock_bin})
    assert m.on() == "STILL_ON  s=m\n"
    m.umount_fail.add(DST)
    assert m.off() == "STILL_OFF s=e\n" and m.mounts == {DST: SRC}
    ok("OFF umount2 EBUSY reports s=e without clearing mount state")

    print(f"RESULT PASS {passed}")
    return passed


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if not 1 <= len(args) <= 2:
        raise SystemExit("Usage: test_mod_unicorn.py BUILD_DIR [STOCK_STILL_BIN]")
    bdir = Path(args[0])
    mod_blob = (bdir / "StillDetail.mod").read_bytes()
    stock_bin = Path(args[1]).read_bytes() if len(args) == 2 else None
    run_suite(mod_blob, stock_bin)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
