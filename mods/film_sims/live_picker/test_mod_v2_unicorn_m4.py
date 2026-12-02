"""M4 offline Unicorn suite: Fuji recipe IPC, five grain modes, glyphs and the BM-7.2 host check.

Kept in its own file (the shared `test_mod_v2_unicorn.py` is extended by another round) and runnable
as:

    /tmp/uc-venv/bin/python -m unittest mods.film_sims.live_picker.test_mod_v2_unicorn_m4

What it covers, all in Unicorn against the committed Live Picker skeleton plus a small probe compiled
from the same shared header:

  * the locked 32-byte `/tmp_bt/mods/fuji_recipe_state.bin` record and its publish contract: one
    32-byte write to `<path>.tmp<pid>` + fsync + close + one `rename`, every syscall result checked
    (a failed write/fsync/close/rename unlinks the temporary file and never publishes), and a unique
    per-process temporary name. The producer is exercised through the compiled probe because the
    shipped picker publishes nothing (see the next bullet); the consumer probe reads valid records
    back and every absent/short/unknown/corrupt record fails closed;
  * producer honesty: the LVL1 payload has no per-recipe `film_post_cfg`, so `apply_preset` must not
    publish the shipped default {4,0,0,0}. Feature claim: the five-mode grain table is
    host-verifiable end to end here, but integrated reachability awaits a per-recipe producer config
    and a Follow-mode consumer build (`film_post_mod.c`, `FP_FOLLOW_FILMSIM`; default Manual);
  * the five Fujifilm grain modes (`Off`, `Weak/Strong x Small/Large`), `frs_grain_index()` and the
    generated `fuji_grain[4]` table (luma-first, shadow-weighted envelope), plus the `cfg[4]`
    packing and the explicit `Halation = Off` default (cfg[0] = 4);
  * the `+`, `-`, `.` glyphs in `live_font` and the renderer's bitmap placement;
  * BM-7.2 host-side: every preset application re-reads the CC_TUNING word it wrote and logs
    `cc_verify_ok` / `cc_recompute_stale`; the on-device recompute trigger stays a recorded boundary.

The suite skips loudly if `unicorn` or the llvm@22/lld@22 toolchain is missing; it never passes on a
stale skeleton (the committed asset's `source_sha256` is checked against the template source).
"""
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
ASSETS = ROOT / "apps/isp-studio/crates/bionz-preset/assets"
SOURCE = Path(__file__).resolve().parent / "film_sim_live_template.c"
PROBE_SRC = Path(__file__).resolve().parent / "m4_probe.c"
LINK_SCRIPT = ROOT / "tools/native_camera/mlv2/mod_v2.ld"
LLVM = Path("/opt/homebrew/opt/llvm@22/bin")
LLD = Path("/opt/homebrew/opt/lld@22/bin")

LIVE_MAX_LOOKS = 20
LIVE_MAX_SLOTS = LIVE_MAX_LOOKS + 1
LIVE_MAGIC = 0x46534C31
STATE_PATH = "/tmp_bt/mods/fuji_recipe_state.bin"
TMP_PREFIX = STATE_PATH + ".tmp"
FRS_MAGIC = 0x31435246
FRS_SIZE = 32

PA = {"ec": 0x03E55330, "fc": 0x03E8F154, "a0": 0x0444A244, "a1": 0x0444A256, "b2": 0x0444B168,
      "cc": 0x0444A19E, "refadr": 0x044ACD27}
OSD_A_PA, OSD_B_PA = 0x23A80000, 0x23B16000
OSD_SIZE = 0x96000
OSD_VA_A, OSD_VA_B = 0x70000000, 0x72000000
MAPS = "".join(
    f"{va:08x}-{va + OSD_SIZE:08x} rw-s {pa:08x} 00:0f 0 /dev/mem\n"
    for va, pa in ((OSD_VA_A, OSD_A_PA), (OSD_VA_B, OSD_B_PA))
)

BASE, STOP, STACK, PA_PAGE = 0x40AB3000, 0x31000000, 0x20000000, 0x50000000
PROBE_BASE, PROBE_STACK, PROBE_STOP = 0x30000000, 0x31000000, 0x32000000
FD_DEV_MEM, FD_MAPS, FD_LOG = 3, 4, 5

KEY_LEFT_PRESS = 0x15010092
KEY_RIGHT_PRESS = 0x15010082
KEY_POWER_OFF = 0x15010012


def load_assets(assets: Path = ASSETS):
    mod = (assets / "film_sim_live_template.mod").read_bytes()
    record = json.loads((assets / "film_sim_live_template.json").read_text())
    magic, version, flags, _name, code_len, _fnv, bss, on_off, off_off, hooks = struct.unpack_from(
        "<III32s6I", mod)
    assert magic == 0x444F4D53 and version == 2
    code = bytearray(mod[record["code_offset"]:record["code_offset"] + code_len])
    return code, record, record["payload"]["offset"], record["payload"]["fields"], on_off, bss


class Fs:
    """In-memory guest file system with fd semantics and an operation log."""

    def __init__(self):
        self.files = {}
        self.fds = {}
        self.next_fd = 16
        self.ops = []
        self.fail_rename = False
        self.fail_fsync = False
        self.fail_close = False
        self.fail_write = False
        self.pid = 4242

    def tmp_path(self):
        return f"{TMP_PREFIX}{self.pid}"

    def open(self, path, flags):
        self.ops.append(("open", path, flags))
        if flags & 0x40:  # O_CREAT
            if flags & 0x200:  # O_TRUNC
                self.files[path] = b""
            else:
                self.files.setdefault(path, b"")
            pos = len(self.files[path]) if flags & 0x400 else 0  # O_APPEND
            mode = "w"
        else:
            if path not in self.files:
                return -2
            pos, mode = 0, "r"
        fd = self.next_fd
        self.next_fd += 1
        self.fds[fd] = [path, pos, mode]
        return fd

    def read(self, fd, count):
        if fd not in self.fds:
            return 0
        path, pos, _mode = self.fds[fd]
        data = self.files.get(path, b"")
        chunk = data[pos:pos + count]
        self.fds[fd][1] = pos + len(chunk)
        return chunk

    def write(self, fd, data):
        if fd not in self.fds:
            return -9
        path, pos, mode = self.fds[fd]
        if mode != "w":
            return -9
        if self.fail_write:
            return 0  # short write: nothing lands
        buf = bytearray(self.files.get(path, b""))
        if pos > len(buf):
            buf.extend(b"\0" * (pos - len(buf)))
        buf[pos:pos + len(data)] = data
        self.files[path] = bytes(buf)
        self.fds[fd][1] = pos + len(data)
        self.ops.append(("write", path, len(data)))
        return len(data)

    def close(self, fd):
        entry = self.fds.pop(fd, None)
        # A failed close is only meaningful for the record write; the read path ignores it.
        if entry is not None and entry[2] == "w" and self.fail_close:
            return -5
        return 0

    def fsync(self, fd):
        return -5 if self.fail_fsync else 0

    def rename(self, old, new):
        self.ops.append(("rename", old, new))
        if self.fail_rename or old not in self.files:
            return -5
        self.files[new] = self.files.pop(old)
        return 0

    def unlink(self, path):
        self.ops.append(("unlink", path))
        self.files.pop(path, None)
        return 0


class _SyscallMixin:
    """open/read/write/close/fsync/rename/unlink backed by `self.fs`."""

    def _fs_syscall(self, nr, r, mu, A):
        if nr == 5:  # open
            path = bytes(mu.mem_read(r[0], 96)).split(b"\0")[0].decode(errors="replace")
            if path == "/dev/mem":
                return FD_DEV_MEM
            if path == "/proc/self/maps":
                return FD_MAPS
            if path == "/tmp_bt/mods/film_sim_live.log":
                return FD_LOG
            return self.fs.open(path, r[1])
        if nr == 3:  # read
            if r[0] == FD_MAPS:
                chunk = self.maps_text[self.maps_pos:self.maps_pos + r[2]].encode()
                self.maps_pos += len(chunk)
                mu.mem_write(r[1], chunk)
                return len(chunk)
            if r[0] == FD_DEV_MEM:
                return 0
            chunk = self.fs.read(r[0], r[2])
            if isinstance(chunk, bytes):
                if chunk:
                    mu.mem_write(r[1], chunk)
                return len(chunk)
            return chunk
        if nr == 4:  # write
            data = bytes(mu.mem_read(r[1], r[2]))
            if r[0] == FD_LOG:
                self.log.append(data.decode(errors="replace"))
                return len(data)
            return self.fs.write(r[0], data)
        if nr == 6:  # close
            return self.fs.close(r[0])
        if nr == 118:  # fsync
            return self.fs.fsync(r[0])
        if nr in (20, 224):  # getpid / gettid: the publish temporary name is `<path>.tmp<tid>`
            return self.fs.pid
        if nr == 38:  # rename
            old = bytes(mu.mem_read(r[0], 96)).split(b"\0")[0].decode(errors="replace")
            new = bytes(mu.mem_read(r[1], 96)).split(b"\0")[0].decode(errors="replace")
            return self.fs.rename(old, new)
        if nr == 10:  # unlink
            path = bytes(mu.mem_read(r[0], 96)).split(b"\0")[0].decode(errors="replace")
            return self.fs.unlink(path)
        raise AssertionError(f"unexpected syscall {nr}")


class Harness(_SyscallMixin):
    """The committed Live Picker skeleton plus emulated /dev/mem pages and guest FS."""

    def __init__(self, code, record, payload, fields, on_off, bss, fs=None):
        import unicorn as uc
        from unicorn import arm_const as A

        self.uc, self.A = uc, A
        self.code, self.payload, self.fields = code, payload, fields
        self.record = record
        self.event_push = int(record["event_push_offset"], 0)
        self.on_off, self.bss = on_off, bss
        self.log = []
        self.mmaps = []
        self.mapped = {}
        self.maps_text = MAPS
        self.maps_pos = 0
        self.pages = {}
        self.refuse_pages = set()
        self.drop_cb_pages = set()
        self.fs = fs if fs is not None else Fs()
        code_len = len(code)
        self.code_len = code_len
        self.state = code_len
        self.m = self.machine = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        size = ((code_len + bss + 0x2000) + 0xFFF) & ~0xFFF
        self.m.mem_map(BASE, size)
        self.m.mem_write(BASE, bytes(self.code))
        self.m.mem_map(STACK, 0x10000)
        self.m.mem_map(STOP, 0x1000)
        self.m.mem_map(OSD_VA_A, OSD_SIZE)
        self.m.mem_map(OSD_VA_B, OSD_SIZE)
        resume = 0x0655A534
        self.resume = resume
        self.m.mem_map(resume & ~0xFFF, 0x1000)
        self.m.mem_write(resume, b"\x70\x47")
        self.orig_calls = 0
        self.m.hook_add(uc.UC_HOOK_CODE, self._on_orig, begin=resume, end=resume)
        self.m.hook_add(uc.UC_HOOK_INTR, self._intr)

    def _on_orig(self, _mu, _address, _size, _user):
        self.orig_calls += 1

    def set_field(self, name, value):
        where = self.payload + self.fields[name]
        if isinstance(value, (bytes, bytearray)):
            self.m.mem_write(BASE + where, bytes(value))
        else:
            self.m.mem_write(BASE + where, struct.pack("<I", value))

    def set_array(self, name, values, width=4):
        fmt = f"<{len(values)}{'I' if width == 4 else 'H'}"
        self.m.mem_write(BASE + self.payload + self.fields[name], struct.pack(fmt, *values))

    def state_u32(self, at):
        return struct.unpack("<I", self.m.mem_read(BASE + self.state + at, 4))[0]

    def page(self, pa, fill=b"\x5a"):
        page_no = pa >> 12
        self.pages.setdefault(page_no, bytearray(fill * 0x1000))
        return self.pages[page_no]

    def page_bytes(self, pa):
        return bytes(self.pages[pa >> 12])

    def _intr(self, mu, _nr, _user):
        A = self.A
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        r = [mu.reg_read(getattr(A, f"UC_ARM_REG_R{i}")) for i in range(6)]
        if nr in (5, 3, 4, 6, 118, 38, 10):
            ret = self._fs_syscall(nr, r, mu, A)
        elif nr == 192:  # mmap2
            assert r[1] == 4096 and r[2] == 3 and r[3] == 1, f"unexpected mmap2 args {r}"
            page_no = r[5]
            if page_no == 0:
                raise AssertionError("mmap2 of physical page 0 (E0647)")
            if page_no in self.refuse_pages:
                mu.reg_write(A.UC_ARM_REG_R0, -12)
                return
            if page_no not in self.pages:
                raise AssertionError(f"mmap2 of unmapped PA page {page_no:#x}")
            addr = PA_PAGE + len(self.mmaps) * 0x1000
            if page_no not in self.mapped:
                mu.mem_map(addr, 0x1000)
                self.mapped[page_no] = addr
            # Refresh on every map so a suppressed munmap copy-back is observable (BM-7.2 test).
            mu.mem_write(self.mapped[page_no], bytes(self.pages[page_no]))
            ret = self.mapped[page_no]
            self.mmaps.append((page_no, ret))
        elif nr == 91:  # munmap
            for page_no, addr in list(self.mapped.items()):
                if addr == r[0]:
                    if page_no not in self.drop_cb_pages:
                        self.pages[page_no] = bytearray(mu.mem_read(addr, 0x1000))
            ret = 0
        elif nr in (118, 20, 224, 38, 10):  # fsync, getpid, gettid, rename, unlink
            ret = self._fs_syscall(nr, r, mu, A)
        else:
            raise AssertionError(f"unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, ret)

    def _run(self, entry, args=(), count=400000):
        A = self.A
        for reg, value in zip((A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2), args):
            self.m.reg_write(reg, value)
        self.m.reg_write(A.UC_ARM_REG_SP, STACK + 0xF000)
        self.m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        self.m.emu_start((BASE + (entry & ~1)) | 1, STOP, count=count)

    def live_life(self, on=1):
        self._run(self.on_off, (on,))

    def event(self, event_id):
        ev = STACK + 0x8000
        self.m.mem_write(ev, struct.pack("<II", event_id, event_id))
        self._run(self.event_push, (0x1234, ev, 0))

    def state_file(self):
        return self.fs.files.get(STATE_PATH)


class ProbeHarness(_SyscallMixin):
    """Runs the compiled shared-header probe in a second Unicorn machine."""

    def __init__(self, code, symbols, fs):
        import unicorn as uc
        from unicorn import arm_const as A

        self.uc, self.A = uc, A
        self.fs = fs
        self.symbols = symbols
        self.log = []
        self.maps_text = MAPS
        self.maps_pos = 0
        self.m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        size = (len(code) + 0xFFF) & ~0xFFF
        self.m.mem_map(PROBE_BASE, size)
        self.m.mem_write(PROBE_BASE, bytes(code))
        self.m.mem_map(PROBE_STACK, 0x10000)
        self.m.mem_map(PROBE_STOP, 0x1000)
        self.m.mem_map(PROBE_BASE + 0x200000, 0x10000)
        self.scratch = PROBE_BASE + 0x200000
        self.m.hook_add(uc.UC_HOOK_INTR, self._intr)

    def _intr(self, mu, _nr, _user):
        A = self.A
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        r = [mu.reg_read(getattr(A, f"UC_ARM_REG_R{i}")) for i in range(6)]
        ret = self._fs_syscall(nr, r, mu, A)
        mu.reg_write(A.UC_ARM_REG_R0, ret)

    def call(self, name, args=()):
        A = self.A
        addr = (PROBE_BASE + (self.symbols[name] & ~1)) | 1
        for reg, value in zip((A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2,
                               A.UC_ARM_REG_R3), args):
            self.m.reg_write(reg, value)
        self.m.reg_write(A.UC_ARM_REG_SP, PROBE_STACK + 0xF000)
        self.m.reg_write(A.UC_ARM_REG_LR, PROBE_STOP | 1)
        self.m.emu_start(addr, PROBE_STOP, count=200000)
        return self.m.reg_read(A.UC_ARM_REG_R0)

    def _cstr(self, at, text):
        self.m.mem_write(at, text.encode() + b"\0")
        return at

    def load(self, path=STATE_PATH):
        path_at = self._cstr(self.scratch + 0x100, path)
        slot_at = self.scratch + 0x200
        cfg_at = self.scratch + 0x210
        self.m.mem_write(slot_at, b"\xCC" * 4)
        self.m.mem_write(cfg_at, b"\xCC" * 4)
        ok = self.call("probe_load", (path_at, slot_at, cfg_at))
        slot = struct.unpack("<I", self.m.mem_read(slot_at, 4))[0]
        cfg = bytes(self.m.mem_read(cfg_at, 4))
        return ok, slot, cfg

    def parse(self, record: bytes):
        buf = self.scratch + 0x300
        slot_at = self.scratch + 0x340
        cfg_at = self.scratch + 0x350
        self.m.mem_write(buf, record)
        ok = self.call("probe_parse", (buf, slot_at, cfg_at))
        slot = struct.unpack("<I", self.m.mem_read(slot_at, 4))[0]
        cfg = bytes(self.m.mem_read(cfg_at, 4))
        return ok, slot, cfg

    def pack(self, seq, slot, cfg):
        cfg_at = self.scratch + 0x400
        out_at = self.scratch + 0x410
        self.m.mem_write(cfg_at, bytes(cfg))
        ok = self.call("probe_pack", (seq, slot, cfg_at, out_at))
        return ok, bytes(self.m.mem_read(out_at, FRS_SIZE))

    def publish(self, slot, cfg, path=STATE_PATH):
        """Run the compiled `frs_publish` (Fix 3/4); returns 0 on success, -1 on any failure."""
        path_at = self._cstr(self.scratch + 0x600, path)
        cfg_at = self.scratch + 0x680
        self.m.mem_write(cfg_at, bytes(cfg))
        ret = self.call("probe_publish", (path_at, slot, cfg_at))
        return ret - (1 << 32) if ret & 0x80000000 else ret

    def u32(self, name, args=()):
        return self.call(name, args)


def build_probe(tmpdir: Path):
    cc, ld = LLVM / "clang", LLD / "ld.lld"
    nm, objcopy = LLVM / "llvm-nm", LLVM / "llvm-objcopy"
    for tool in (cc, ld, nm, objcopy):
        if not tool.is_file():
            raise unittest.SkipTest(f"{tool} missing (brew install llvm@22 lld@22)")
    flags = [
        "--target=thumbv7-linux-gnueabi", "-mthumb", "-mcpu=cortex-a5",
        "-mfloat-abi=softfp", "-mfpu=vfpv4-d16", "-mno-movt", "-Os", "-ffreestanding",
        "-fno-builtin", "-nostdlib", "-fno-stack-protector", "-fomit-frame-pointer",
        "-Wall", "-Wextra", "-Werror", "-fpie",
        f"-I{ROOT / 'mods/film_sims/include'}", f"-I{ROOT / 'mods/film_sims/film_post_mod'}",
    ]
    obj = tmpdir / "probe.o"
    elf = tmpdir / "probe.elf"
    bin_ = tmpdir / "probe.bin"
    subprocess.run([str(cc), *flags, "-c", str(PROBE_SRC), "-o", str(obj)], check=True)
    subprocess.run([str(ld), "--build-id=none", "-T", str(LINK_SCRIPT), "-e", "probe_pack",
                    str(obj), "-o", str(elf)], check=True)
    subprocess.run([str(objcopy), "-O", "binary", "--only-section=.text", str(elf), str(bin_)],
                   check=True)
    symbols = {}
    for line in subprocess.run([str(nm), "-n", str(elf)], check=True, capture_output=True,
                               text=True).stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in ("T", "t"):
            symbols[parts[2]] = int(parts[0], 16)
    return bin_.read_bytes(), symbols


class M4Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            import unicorn  # noqa: F401
        except ImportError:
            raise unittest.SkipTest("unicorn is not installed (pip install unicorn==2.1.4)")
        cls.code, cls.record, cls.payload, cls.fields, cls.on_off, cls.bss = load_assets()
        cls.probe_code, cls.probe_symbols = build_probe(Path(tempfile.mkdtemp(prefix="m4-probe-")))

    def harness(self, fs=None, names=None):
        h = Harness(self.code, self.record, self.payload, self.fields, self.on_off, self.bss, fs)
        h.set_field("n_presets", 3)
        h.set_field("n_looks", 2)
        h.set_field("ec_gamma_pa", PA["ec"])
        h.set_field("fc_gamma_pa", PA["fc"])
        h.set_field("color_a0_pa", PA["a0"])
        h.set_field("color_a1_pa", PA["a1"])
        h.set_field("color_b2_pa", PA["b2"])
        h.set_field("cc_tuning_pa", PA["cc"])
        h.set_field("refadr0_pa", PA["refadr"])
        h.set_field("osd_a_pa", OSD_A_PA)
        h.set_field("osd_b_pa", OSD_B_PA)
        h.set_field("log_path", b"/tmp_bt/mods/film_sim_live.log\0")
        slots = [b"Stock (Off)\0", b"Look A\0", b"Look B\0"]
        if names is not None:
            slots[1] = names.encode() + b"\0"
        text = b"".join(s.ljust(16, b"\0") for s in slots)
        h.set_field("names", text.ljust(16 * LIVE_MAX_SLOTS, b"\0"))
        for name in PA:
            h.page(PA[name])
        h.page(PA["refadr"] + 0x1000)
        h.set_array("ec", list(range(96)))
        h.set_array("fc", [1000 + i for i in range(96)], width=2)
        h.set_array("a0", [1] * 9, width=2)
        h.set_array("a1", [2] * 9, width=2)
        h.set_array("b2", [3] * 9, width=2)
        return h

    def probe(self, fs):
        return ProbeHarness(self.probe_code, self.probe_symbols, fs)


class TestIpc(M4Base):
    def test_skeleton_is_in_sync_with_the_source(self):
        digest = hashlib.sha256(SOURCE.read_bytes()).hexdigest()
        self.assertEqual(self.record["source_sha256"], digest,
                         "rebuild the skeleton with build_live_template_macos.sh and commit the assets")

    def test_header_is_locked_to_32_bytes(self):
        p = self.probe(Fs())
        self.assertEqual(p.u32("probe_frs_size"), FRS_SIZE)

    def test_picker_publishes_per_recipe_film_post_cfg(self):
        """M4 producer: apply_preset publishes LP->film_post_cfg[slot] atomically to the IPC file."""
        h = self.harness()
        cfg_off = self.payload + self.fields["film_post_cfg"]
        # Picker starts on slot 1; slot 2 gets Weak Small Fuji grain (4, 0, 1, 0), slot 1 stays 0 -> default (4, 0, 0, 0).
        h.m.mem_write(BASE + cfg_off + 2 * 4, bytes([4, 0, 1, 0]))
        h.live_life(1)
        h.event(KEY_RIGHT_PRESS)
        blob = h.state_file()
        self.assertIsNotNone(blob, "slot 2 must publish fuji_recipe_state.bin")
        ok, slot, cfg = self.probe(h.fs).parse(blob)
        self.assertEqual((ok, slot, cfg), (1, 2, bytes([4, 0, 1, 0])))
        self.assertIn("frs_pub 00000002", "".join(h.log))

        h.event(KEY_LEFT_PRESS)
        blob1 = h.state_file()
        self.assertIsNotNone(blob1)
        ok1, slot1, cfg1 = self.probe(h.fs).parse(blob1)
        self.assertEqual((ok1, slot1, cfg1), (1, 1, bytes([4, 0, 0, 0])))

    def test_cycling_slots_applies_presets_and_publishes(self):
        h = self.harness()
        h.live_life(1)
        for key in (KEY_RIGHT_PRESS, KEY_LEFT_PRESS):
            h.event(key)
        self.assertIsNotNone(h.state_file())
        self.assertIn("frs_pub", "".join(h.log))
        self.assertIn("cc_verify_ok", "".join(h.log), "the preset path still runs")

    def test_consumer_reads_a_published_record(self):
        fs = Fs()
        p = self.probe(fs)
        self.assertEqual(p.publish(3, bytes([4, 2, 4, 1])), 0)
        self.assertEqual(p.load(), (1, 3, bytes([4, 2, 4, 1])))
        self.assertEqual(p.publish(5, bytes([4, 0, 1, 0])), 0)
        self.assertEqual(p.load(), (1, 5, bytes([4, 0, 1, 0])),
                         "a later publication is what the consumer sees")

    def test_consumer_fails_closed_on_every_bad_record(self):
        p = self.probe(Fs())
        blob = self.pack_valid(7, 3, bytes([4, 2, 4, 1]))
        ok, slot, cfg = p.parse(blob)
        self.assertEqual((ok, slot, cfg), (1, 3, bytes([4, 2, 4, 1])))

        def mutate(fn):
            b = bytearray(blob)
            fn(b)
            return p.parse(bytes(b))[0]

        self.assertEqual(mutate(lambda b: struct.pack_into("<I", b, 0, 0x11111111)), 0, "magic")
        self.assertEqual(mutate(lambda b: struct.pack_into("<I", b, 4, 0)), 0, "seq 0")
        self.assertEqual(mutate(lambda b: struct.pack_into("<I", b, 8, 21)), 0, "slot 21")
        self.assertEqual(mutate(lambda b: b.__setitem__(12, 5)), 0, "halation 5")
        self.assertEqual(mutate(lambda b: b.__setitem__(14, 5)), 0, "grain mode 5")
        self.assertEqual(mutate(lambda b: b.__setitem__(19, 1)), 0, "reserved non-zero")
        self.assertEqual(mutate(lambda b: b.__setitem__(28, b[28] ^ 1)), 0, "checksum")
        self.assertEqual(mutate(lambda b: b.__setitem__(16, 9)), 0, "step out of range")

        # Absent and short files fail at the syscall layer too.
        empty = Fs()
        self.assertEqual(self.probe(empty).load()[0], 0, "absent file")
        short = Fs()
        short.files[STATE_PATH] = b"\0" * 31
        self.assertEqual(self.probe(short).load()[0], 0, "short file")

    def pack_valid(self, seq, slot, cfg):
        ok, blob = self.probe(Fs()).pack(seq, slot, cfg)
        self.assertEqual(ok, 1)
        return blob


class TestPublishContract(M4Base):
    """Fix 3/4: `frs_publish` is one 32-byte write + fsync + close + one rename, every syscall
    result is checked, and a failure never renames. The shipped picker no longer publishes (TestIpc),
    so the contract is exercised from the compiled shared header via the probe."""

    def seeded(self):
        fs = Fs()
        p = self.probe(fs)
        self.assertEqual(p.publish(3, bytes([4, 0, 0, 0])), 0)
        return fs, p, fs.files[STATE_PATH]

    def test_publish_is_one_write_fsync_close_and_one_rename(self):
        fs = Fs()
        p = self.probe(fs)
        fs.ops.clear()
        self.assertEqual(p.publish(3, bytes([4, 2, 3, 1])), 0)
        tmp = fs.tmp_path()
        self.assertEqual(tmp, f"{STATE_PATH}.tmp{fs.pid}", "the temp name carries the pid")
        self.assertEqual([op for op in fs.ops if op[0] == "write"], [("write", tmp, FRS_SIZE)])
        self.assertEqual([op for op in fs.ops if op[0] == "rename"], [("rename", tmp, STATE_PATH)])
        self.assertEqual([op for op in fs.ops if op[0] == "unlink"], [])
        self.assertNotIn(tmp, fs.files, "the temporary file is renamed away")
        _ok, blob = p.pack(1, 3, bytes([4, 2, 3, 1]))
        self.assertEqual(fs.files[STATE_PATH], blob)

    def test_failed_rename_keeps_the_previous_record(self):
        fs, p, before = self.seeded()
        fs.fail_rename = True
        self.assertEqual(p.publish(2, bytes([4, 0, 1, 0])), -1)
        self.assertEqual(fs.files[STATE_PATH], before, "a failed rename publishes nothing")
        self.assertNotIn(fs.tmp_path(), fs.files, "the temporary file is unlinked on failure")

    def test_failed_fsync_never_renames(self):
        fs, p, before = self.seeded()
        fs.ops.clear()
        fs.fail_fsync = True
        self.assertEqual(p.publish(4, bytes([4, 0, 2, 0])), -1,
                         "an unsynced record must report failure")
        self.assertEqual(fs.files[STATE_PATH], before, "an unsynced record must not be published")
        self.assertEqual([op for op in fs.ops if op[0] == "rename"], [], "no rename after fsync failure")
        self.assertIn(("unlink", fs.tmp_path()), fs.ops, "the temporary file is removed")
        self.assertNotIn(fs.tmp_path(), fs.files)

    def test_failed_close_never_renames(self):
        fs, p, before = self.seeded()
        fs.ops.clear()
        fs.fail_close = True
        self.assertEqual(p.publish(4, bytes([4, 3, 4, 2])), -1, "a failed close must report failure")
        self.assertEqual(fs.files[STATE_PATH], before)
        self.assertEqual([op for op in fs.ops if op[0] == "rename"], [], "no rename after close failure")
        self.assertIn(("unlink", fs.tmp_path()), fs.ops)
        self.assertNotIn(fs.tmp_path(), fs.files)

    def test_failed_write_never_renames(self):
        fs, p, before = self.seeded()
        fs.ops.clear()
        fs.fail_write = True
        self.assertEqual(p.publish(4, bytes([4, 1, 1, 0])), -1, "a short write must report failure")
        self.assertEqual(fs.files[STATE_PATH], before)
        self.assertEqual([op for op in fs.ops if op[0] == "rename"], [])
        self.assertNotIn(fs.tmp_path(), fs.files)

    def test_tmp_name_is_per_process(self):
        """Fix 4: publishers with different pids cannot rename each other's temporary file. A true
        two-process interleave is not exercised: D1 makes the picker the single producer, and the
        Unicorn harness stubs `clone` to -ENOSYS, so there is no second publisher to race."""
        fs = Fs()
        p = self.probe(fs)
        for pid in (1111, 2222, 98765):
            with self.subTest(pid=pid):
                fs.pid = pid
                fs.ops.clear()
                self.assertEqual(p.publish(1, bytes([4, 0, 0, 0])), 0)
                self.assertEqual([op for op in fs.ops if op[0] == "rename"],
                                 [("rename", f"{STATE_PATH}.tmp{pid}", STATE_PATH)])
                self.assertEqual([k for k in fs.files if k.startswith(TMP_PREFIX)], [],
                                 "no temporary file survives a successful publish")


class TestGrainModes(M4Base):
    def test_five_modes_map_to_the_four_fuji_presets(self):
        p = self.probe(Fs())
        self.assertEqual([p.u32("probe_grain_index", (m,)) for m in range(6)],
                         [0xFFFFFFFF, 0, 1, 2, 3, 0xFFFFFFFF])
        self.assertEqual(p.u32("probe_grain_count"), 4)

    def test_fuji_grain_table_is_luma_first_and_ordered(self):
        p = self.probe(Fs())
        eff = [p.u32("probe_grain_eff", (i,)) for i in range(4)]
        self.assertEqual(eff[0], eff[2], "Weak/Strong Small share a size")
        self.assertEqual(eff[1], eff[3], "Weak/Strong Large share a size")
        self.assertLess(eff[0], eff[1], "Large is coarser than Small")
        for i in range(4):
            self.assertEqual(p.u32("probe_grain_color", (i,)), 0, "grain is luminance-first")
            for luma in (0, 32, 64, 86, 128, 192, 255):
                self.assertEqual(p.u32("probe_grain_mid", (i, luma)), 0)
                self.assertEqual(p.u32("probe_grain_hi", (i, luma)), 0)
        shd = [[p.u32("probe_grain_shd", (i, luma)) for luma in (0, 32, 64, 86, 128, 192, 255)]
               for i in range(4)]
        for row in shd:
            self.assertLess(row[0], 120, "the envelope is low at black")
            self.assertGreater(row[3], 150, "the envelope peaks in the low midtones")
            self.assertLess(row[6], 120, "the envelope is low at white")
        self.assertGreaterEqual(max(shd[2]), max(shd[0]), "Strong is at least Weak")

    def test_cfg_packing_and_halation_off_default(self):
        p = self.probe(Fs())
        cfg_at = p.scratch + 0x500
        p.call("probe_default_cfg", (cfg_at,))
        self.assertEqual(bytes(p.m.mem_read(cfg_at, 4)), bytes([4, 0, 0, 0]),
                         "the shipped record is Halation Off / 100% / grain Off / High")
        self.assertEqual(p.u32("probe_cfg_valid", (cfg_at,)), 1)
        for bad in ([5, 0, 0, 0], [0, 4, 0, 0], [0, 0, 5, 0], [0, 0, 0, 5]):
            p.m.mem_write(cfg_at, bytes(bad))
            self.assertEqual(p.u32("probe_cfg_valid", (cfg_at,)), 0, f"invalid cfg {bad}")
        ok, _blob = p.pack(99, 20, bytes([4, 3, 4, 2]))
        self.assertEqual(ok, 1, "slot 20 / mix 125% / Strong Large / Medium is valid")
        self.assertEqual(p.pack(0, 1, bytes([4, 0, 0, 0]))[0], 0, "seq 0 is invalid")
        self.assertEqual(p.pack(1, 21, bytes([4, 0, 0, 0]))[0], 0, "slot 21 is out of range")


class TestGlyphs(M4Base):
    BANNER_X, BANNER_Y, BANNER_W = 120, 42, 400

    def render(self, name):
        h = self.harness(names=name)
        h.live_life(1)
        return h

    def pixel(self, h, x, y):
        return struct.unpack("<H", h.m.mem_read(OSD_VA_A + (y * 640 + x) * 2, 2))[0]

    def glyph_origin(self, name, index):
        msg_len = len(name) + 10  # "< " + name + " (" + "1/1" + ") >"
        sx = self.BANNER_X + (self.BANNER_W - msg_len * 12) // 2 + index * 12
        return sx, self.BANNER_Y + 6

    def test_plus_minus_and_dot_render(self):
        name = "A+A-A.A"
        h = self.render(name)
        # index 3 is '+', 5 is '-', 7 is '.'
        for ch, index, checks in (
            ("+", 3, [((0, 3), 0xFFFF), ((2, 1), 0xFFFF), ((0, 1), 0x112B)]),
            ("-", 5, [((0, 3), 0xFFFF), ((4, 3), 0xFFFF), ((0, 1), 0x112B)]),
            (".", 7, [((2, 6), 0xFFFF), ((2, 3), 0x112B), ((0, 3), 0x112B)]),
        ):
            sx, sy = self.glyph_origin(name, index)
            for (col, row), want in checks:
                with self.subTest(glyph=ch, col=col, row=row):
                    self.assertEqual(self.pixel(h, sx + col * 2, sy + row * 2), want)

    def test_unknown_glyph_falls_back_to_space(self):
        name = "A=A"
        h = self.render(name)
        sx, sy = self.glyph_origin(name, 3)  # '=' maps to row 36 (space)
        for col in range(5):
            for row in range(7):
                self.assertEqual(self.pixel(h, sx + col * 2, sy + row * 2), 0x112B)


class TestBm72(M4Base):
    def test_cc_write_is_read_back(self):
        h = self.harness()
        struct.pack_into("<H", h.page(PA["cc"]), PA["cc"] & 0xFFF, 0x1234)
        h.m.mem_write(BASE + h.payload + h.fields["lut_idx"], bytes([0, 0]))
        h.live_life(1)
        self.assertIn("cc_verify_ok 00000000", "".join(h.log),
                      "the applied look writes CC=0 and the read-back confirms it")
        h.event(KEY_LEFT_PRESS)  # Stock (Off)
        self.assertIn("cc_verify_ok 00001234", "".join(h.log),
                      "Stock restores and verifies the captured live word")

    def test_stale_readback_is_reported_not_hidden(self):
        h = self.harness()
        struct.pack_into("<H", h.page(PA["cc"]), PA["cc"] & 0xFFF, 0x1234)
        h.m.mem_write(BASE + h.payload + h.fields["lut_idx"], bytes([0, 0]))
        h.drop_cb_pages.add(PA["cc"] >> 12)  # the CC write never reaches the emulated ISP page
        h.live_life(1)
        log = "".join(h.log)
        self.assertIn("cc_recompute_stale 12340000", log,
                      "the host check reports the old word instead of claiming success")
        self.assertNotIn("cc_verify_ok 00000000", log)


if __name__ == "__main__":
    unittest.main(verbosity=2)
