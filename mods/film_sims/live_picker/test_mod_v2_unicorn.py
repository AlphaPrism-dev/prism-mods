"""Offline Unicorn regression suite for the Live Picker SMOD v2 template (no camera, no toolchain).

Usage: python mods/film_sims/live_picker/test_mod_v2_unicorn.py [ASSETS_DIR]

Loads the committed skeleton (`apps/isp-studio/crates/bionz-preset/assets/film_sim_live_template.mod`
plus its `.json` layout) the way Mod Loader v2 does and runs `live_life` / `live_event_push`
against emulated `/dev/mem` pages and a synthetic `/proc/self/maps`.

Covered (BM-7.5):
  * `PA == 0` and out-of-range physical addresses fail closed: no `mmap2` for that page;
  * a wrong `ORIL` header refuses to arm and writes nothing;
  * `n_presets` of 0, 1 and more than `LIVE_MAX_SLOTS` is guarded (`live_life`, `apply_preset`,
    `draw_banner`) and never underflows `n_presets - 1`;
  * `write_table()` straddling a `0x...ff8` page boundary writes all 384 EC bytes across both
    4 KiB pages and leaves their neighbours alone;
  * the OSD banner bases come from the payload (`osd_a_pa` / `osd_b_pa`), not the old constants.

The suite needs `unicorn` (2.1.x) and the rebuilt skeleton; it skips, loudly, when either is
missing instead of passing on a stale asset.
"""
import json
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DEFAULT_ASSETS = ROOT / "apps/isp-studio/crates/bionz-preset/assets"

LIVE_MAX_LOOKS = 20  # film_sim_live_payload.h
LIVE_MAX_SLOTS = LIVE_MAX_LOOKS + 1
LIVE_MAGIC = 0x46534C31  # "FSL1"
PA = {"ec": 0x03E55330, "fc": 0x03E8F154, "a0": 0x0444A244, "a1": 0x0444A256, "b2": 0x0444B168,
      "cc": 0x0444A19E, "refadr": 0x044ACD27}
ORIL_PA = 0x035C6000
ORIL_B8 = 0x644D3380
ORIL_BC = 0x000CEE64
OSD_A_PA = 0x23A80000
OSD_B_PA = 0x23B16000
OSD_SIZE = 0x96000  # one 640x480 RGBA4444 frame, E0044
# The /dev/mem offset column carries the physical address; `lo` is the VA the banner writes at.
OSD_VA_A, OSD_VA_B = 0x70000000, 0x72000000
MAPS = "".join(
    f"{va:08x}-{va + OSD_SIZE:08x} rw-s {pa:08x} 00:0f 0 /dev/mem\n"
    for va, pa in ((OSD_VA_A, OSD_A_PA), (OSD_VA_B, OSD_B_PA))
)

BASE = 0x40AB3000        # load address of the mod code
STOP = 0x31000000        # return address
STACK = 0x20000000
PA_PAGE = 0x50000000     # emulated /dev/mem mappings, one 4 KiB page each
FD_DEV_MEM, FD_MAPS, FD_LOG = 3, 4, 5


def load_assets(assets: Path):
    mod = (assets / "film_sim_live_template.mod").read_bytes()
    record = json.loads((assets / "film_sim_live_template.json").read_text())
    magic, version, flags, _name, code_len, _fnv, bss, on_off, off_off, hooks = struct.unpack_from("<III32s6I", mod)
    assert magic == 0x444F4D53 and version == 2
    code = bytearray(mod[record["code_offset"]:record["code_offset"] + code_len])
    payload = record["payload"]["offset"]
    fields = record["payload"]["fields"]
    if "oril_b8" not in fields:
        raise unittest.SkipTest(
            "the committed live skeleton predates the ORIL/OSD payload fields; rebuild it with "
            "mods/film_sims/live_picker/build_live_template_macos.sh"
        )
    return code, record, payload, fields, on_off, bss


class Harness:
    """One Unicorn machine: mod code plus emulated physical pages."""

    def __init__(self, code, record, payload, fields, on_off, bss):
        import unicorn as uc
        from unicorn import arm_const as A

        self.uc, self.A = uc, A
        self.code, self.payload, self.fields = code, payload, fields
        self.on_off, self.bss = on_off, bss
        self.fields_at = dict(fields)
        self.log = []
        self.mmaps = []
        self.mapped = {}
        self.maps_text = MAPS
        self.maps_pos = 0
        self.pages = {}
        self.refuse_pages = set()  # mmap2 answers -ENOMEM for these physical pages
        code_len = len(code)
        self.code_len = code_len
        self.state = code_len  # __smod_bss starts right after the code
        self.m = self.machine = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        size = ((code_len + bss + 0x2000) + 0xFFF) & ~0xFFF
        self.m.mem_map(BASE, size)
        self.m.mem_write(BASE, bytes(self.code))
        self.m.mem_map(STACK, 0x10000)
        self.m.mem_map(STOP, 0x1000)
        self.m.mem_map(OSD_VA_A, OSD_SIZE)
        self.m.mem_map(OSD_VA_B, OSD_SIZE)
        # The trampoline jumps to the stock libObj.so resume address; a `bx lr` stub stands in.
        resume = 0x0655A534
        self.m.mem_map(resume & ~0xFFF, 0x1000)
        self.m.mem_write(resume, b"\x70\x47")
        self.m.hook_add(uc.UC_HOOK_INTR, self._intr)

    # -- payload ---------------------------------------------------------------
    def set_field(self, name, value):
        where = self.payload + self.fields[name]
        if isinstance(value, (bytes, bytearray)):
            self.m.mem_write(BASE + where, bytes(value))
        else:
            self.m.mem_write(BASE + where, struct.pack("<I", value))

    def set_array(self, name, values, width=4):
        if width == 4:
            data = struct.pack(f"<{len(values)}I", *values)
        else:
            data = struct.pack(f"<{len(values)}H", *values)
        self.m.mem_write(BASE + self.payload + self.fields[name], data)

    def state_u32(self, at):
        return struct.unpack("<I", self.m.mem_read(BASE + self.state + at, 4))[0]

    # -- emulated /dev/mem -----------------------------------------------------
    def page(self, pa, fill=b"\x5a"):
        page_no = pa >> 12
        self.pages.setdefault(page_no, bytearray(fill * 0x1000))
        return self.pages[page_no]

    def page_bytes(self, pa):
        return bytes(self.pages[pa >> 12])

    # -- syscalls --------------------------------------------------------------
    def _intr(self, mu, _nr, _user):
        A = self.A
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        r = [mu.reg_read(getattr(A, f"UC_ARM_REG_R{i}")) for i in range(6)]
        ret = 0
        if nr == 5:  # open
            path = bytes(mu.mem_read(r[0], 96)).split(b"\0")[0].decode(errors="replace")
            ret = {"/dev/mem": FD_DEV_MEM, "/proc/self/maps": FD_MAPS,
                   "/tmp_bt/mods/film_sim_live.log": FD_LOG}.get(path, -1)
        elif nr == 3:  # read
            if r[0] == FD_MAPS:
                chunk = self.maps_text[self.maps_pos:self.maps_pos + r[2]].encode()
                self.maps_pos += len(chunk)
                mu.mem_write(r[1], chunk)
                ret = len(chunk)
            else:
                ret = 0
        elif nr == 4:  # write
            data = bytes(mu.mem_read(r[1], r[2]))
            if r[0] == FD_LOG:
                self.log.append(data.decode(errors="replace"))
            ret = len(data)
        elif nr == 192:  # mmap2
            assert r[1] == 4096 and r[2] == 3 and r[3] == 1, f"unexpected mmap2 args {r}"
            page_no = r[5]
            if page_no == 0:
                raise AssertionError("mmap2 of physical page 0 (E0647)")
            if page_no in self.refuse_pages:
                ret = -12  # ENOMEM: the template must leave the table untouched
                mu.reg_write(A.UC_ARM_REG_R0, ret)
                return
            if page_no not in self.pages:
                raise AssertionError(f"mmap2 of unmapped PA page {page_no:#x}")
            addr = PA_PAGE + len(self.mmaps) * 0x1000
            if page_no not in self.mapped:
                mu.mem_map(addr, 0x1000)
                mu.mem_write(addr, bytes(self.pages[page_no]))
                self.mapped[page_no] = addr
            ret = self.mapped[page_no]
            self.mmaps.append((r[5], ret))
        elif nr == 91:  # munmap: copy the page back
            for page_no, addr in list(self.mapped.items()):
                if addr == r[0]:
                    self.pages[page_no] = bytearray(mu.mem_read(addr, 0x1000))
        elif nr != 6:
            raise AssertionError(f"unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, ret)

    # -- entry points ----------------------------------------------------------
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
        self._run(0x1, (0x1234, ev, 0))  # live_event_push is the first .text.arri_life symbol


class TestLivePicker(unittest.TestCase):
    assets = DEFAULT_ASSETS

    @classmethod
    def setUpClass(cls):
        try:
            import unicorn  # noqa: F401
        except ImportError:
            raise unittest.SkipTest("unicorn is not installed (pip install unicorn==2.1.4)")
        cls.code, cls.record, cls.payload, cls.fields, cls.on_off, cls.bss = load_assets(cls.assets)

    def harness(self, presets=2, oril=0):
        h = Harness(self.code, self.record, self.payload, self.fields, self.on_off, self.bss)
        h.set_field("n_presets", presets)
        h.set_field("n_looks", max(presets - 1, 0))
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
        h.set_field("names", b"Stock (Off)\0\0\0\0\0Look A\0\0\0\0\0\0\0\0\0\0")
        if oril:
            h.set_field("oril_b8", ORIL_B8)
            h.set_field("oril_bc", ORIL_BC)
            page = h.page(ORIL_PA, b"\x00")
            struct.pack_into("<II", page, 0xB8, oril[0], oril[1])
        for name in PA:
            h.page(PA[name])
        # RefAdr[0] is 1215 bytes and straddles the page whenever its offset is past 0xD31.
        h.page(PA["refadr"] + 0x1000)
        h.set_array("ec", list(range(96)))
        h.set_array("fc", [1000 + i for i in range(96)], width=2)
        h.set_array("a0", [1] * 9, width=2)
        h.set_array("a1", [2] * 9, width=2)
        h.set_array("b2", [3] * 9, width=2)
        return h

    # -- cases -----------------------------------------------------------------
    def test_live_life_arms_and_writes_the_look(self):
        h = self.harness()
        h.live_life(1)
        log = "".join(h.log)
        self.assertIn("live_on", log, log)
        self.assertIn("oril_skip", log, "a payload without ORIL words says so instead of passing silently")
        self.assertNotIn("write_fail", log, log)
        ec = h.page_bytes(PA["ec"])[PA["ec"] & 0xFFF:][:384]
        self.assertEqual(ec, struct.pack("<96I", *range(96)), "the first look's EC table was written")

    def test_pa_zero_fails_closed(self):
        h = self.harness()
        h.set_field("ec_gamma_pa", 0)
        h.live_life(1)
        self.assertNotIn(0, [page for page, _ in h.mmaps], "physical page 0 must never be mapped")
        self.assertNotIn(PA["ec"] >> 12, [page for page, _ in h.mmaps])
        self.assertIn("live_on", "".join(h.log))

    def test_out_of_range_pa_fails_closed(self):
        h = self.harness()
        h.set_field("ec_gamma_pa", 0x01000000)
        h.set_field("refadr0_pa", 0x09000000)
        h.live_life(1)
        pages = [page for page, _ in h.mmaps]
        self.assertNotIn(0x01000000 >> 12, pages)
        self.assertNotIn(0x09000000 >> 12, pages)
        self.assertEqual(set(pages) & {0x44AC, 0x44AD}, set(), "no RefAdr page either")

    def test_wrong_oril_header_fails_closed(self):
        h = self.harness(oril=(0x11111111, 0x22222222))
        h.live_life(1)
        self.assertIn("oril_mismatch", "".join(h.log))
        self.assertEqual([page for page, _ in h.mmaps], [ORIL_PA >> 12],
                         "only the ORIL header page is read; no table page is touched")
        self.assertEqual(h.state_u32(0), 0, "the picker must not arm")

    def test_matching_oril_header_arms(self):
        h = self.harness(oril=(ORIL_B8, ORIL_BC))
        h.live_life(1)
        self.assertIn("live_on", "".join(h.log))
        self.assertEqual(h.state_u32(0), LIVE_MAGIC, "the picker arms on the expected image")

    def test_n_presets_is_guarded(self):
        for presets in (0, 1, LIVE_MAX_SLOTS + 1):
            with self.subTest(presets=presets):
                h = self.harness(presets=presets)
                h.live_life(1)
                self.assertIn("n_presets", "".join(h.log), "the guard logs the rejected count")
                self.assertEqual(h.mmaps, [], "nothing is written for an invalid slot count")
                self.assertEqual(h.state_u32(0), 0, "the picker does not arm")
        # Armed first, then the count goes bad under the hook: no underflow, no crash.
        for presets in (0, 1, LIVE_MAX_SLOTS + 1):
            with self.subTest(after_arming=presets):
                h = self.harness()
                h.live_life(1)
                h.set_field("n_presets", presets)
                before = list(h.mmaps)
                h.event(0x15010102)  # the MENU event only clears state; then a RIGHT press
                h.event(0x15010082)
                self.assertEqual(h.mmaps, before, "apply_preset() and draw_banner() stay inert")

    def test_write_table_straddles_a_page_boundary(self):
        h = self.harness()
        start = 0x04400FF8  # 8 bytes before the 4 KiB boundary
        h.set_field("ec_gamma_pa", start)
        h.page(start & ~0xFFF)
        h.page((start & ~0xFFF) + 0x1000)
        h.live_life(1)
        first = h.page_bytes(start & ~0xFFF)
        second = h.page_bytes((start & ~0xFFF) + 0x1000)
        data = struct.pack("<96I", *range(96))
        self.assertEqual(first[0xFF8:], data[:8], "the first 8 bytes stay in the low page")
        self.assertEqual(second[:376], data[8:], "the remaining 376 bytes go to the next page")
        self.assertEqual(first[:0xFF8], b"\x5a" * 0xFF8)
        self.assertEqual(second[376:], b"\x5a" * (0x1000 - 376))

    def test_end_out_of_range_fails_closed(self):
        # The start is inside the image but the 384-byte table would end past 0x05000000.
        h = self.harness()
        h.set_field("ec_gamma_pa", 0x04FFFFF0)
        h.live_life(1)
        log = "".join(h.log)
        self.assertIn("write_fail 04fffff0", log, log)
        self.assertNotIn(0x04FFFFF0 >> 12, [page for page, _ in h.mmaps],
                         "the end-bound check runs before any mmap2")

    def test_second_page_map_failure_leaves_the_table_untouched(self):
        # A 0x...ff8 start straddles; the second mmap2 fails, so neither page may change.
        h = self.harness()
        start = 0x04400FF8
        h.set_field("ec_gamma_pa", start)
        low, high = start & ~0xFFF, (start & ~0xFFF) + 0x1000
        h.page(low)
        h.page(high)
        h.refuse_pages.add(high >> 12)
        h.live_life(1)
        self.assertIn("write_fail 04400ff8", "".join(h.log))
        self.assertEqual(h.page_bytes(low), b"\x5a" * 0x1000, "the first page is not touched")
        self.assertEqual(h.page_bytes(high), b"\x5a" * 0x1000, "and neither is the second")

    def test_osd_base_comes_from_the_payload(self):
        h = self.harness()
        h.live_life(1)
        self.assertEqual(h.state_u32(36), OSD_VA_A, "osd_a is the payload address's mapping base")
        self.assertEqual(h.state_u32(40), OSD_VA_B, "osd_b is the payload address's mapping base")
        # The banner's top-left border pixel proves the framebuffer was touched at those bases.
        for base in (OSD_VA_A, OSD_VA_B):
            at = base + (42 * 640 + 120) * 2
            self.assertEqual(struct.unpack("<H", h.m.mem_read(at, 2))[0], 0xFC2F)
        # A payload without OSD addresses leaves the banner off instead of guessing.
        empty = self.harness()
        empty.set_field("osd_a_pa", 0)
        empty.set_field("osd_b_pa", 0)
        empty.live_life(1)
        self.assertEqual((empty.state_u32(36), empty.state_u32(40)), (0, 0))
        self.assertEqual(bytes(empty.m.mem_read(OSD_VA_A, 0x1000)), b"\x00" * 0x1000,
                         "no banner without a payload address")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        TestLivePicker.assets = Path(sys.argv[1])
    unittest.main(verbosity=2)
