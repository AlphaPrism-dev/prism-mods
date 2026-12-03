#!/usr/bin/env python3
"""WiFiSync transfer speed benchmark (host only, offline, no camera).

Part 1, CRC-32 cost. The core's ws_crc32 is built twice: as it is, and with
WS_CRC_NO_WORDS (each word assembled from four byte loads, as before). It
reports MB/s on this host and, when arm-linux-gnueabi-gcc and unicorn are at
hand, Thumb instructions per byte on the camera's Cortex-A5 (Unicorn), with
the mod's own compiler flags.

Part 2, one RAW after another over loopback, through the real HTTP path: the
host reference server (wifisync_host.c around wifisync_core.c) with the
camera's measured costs put back (card read and CRC per KiB, the pause per
yield, SO_SNDBUF), and a client that reads at a radio's rate, saves nothing,
checks the CRC-32 and acks each file. Scenarios: as measured on the camera; the
CRC change; a radio four times faster, with and without it; three downloads
asked at once.

Calibration, the one file timed on a camera (ILCE-6400, WiFiSync /log of
30/11): serve_ms 9,745, serve_read_ms 2,172, serve_crc_ms 732, serve_send_ms
6,213. The log line has no size: 24,824,576 bytes is the owner's RAW it was
taken to be (95 reads of 256 KiB fit the 628 ms left for the pauses). So 89.6
us per KiB in Fsys_Read, 30.2 us per KiB of CRC, 628 ms left for the 95 yields
(6.6 ms each) and the open, and a radio that took the file at 2.55 MB/s (the
worker waited in send for 64% of the time; about 95 KB go out during the 37 ms
between two sends, far less than the socket buffer).

Run from the repository root:
    python3 mods/wifisync/bench_transfer.py            # both parts, ~2 min
    python3 mods/wifisync/bench_transfer.py --crc-only
    python3 mods/wifisync/bench_transfer.py --files 2 --size 8388608
Writes artifacts/tests/wifisync-bench/receipt.json.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MOD = ROOT / "mods" / "wifisync"
OUT = ROOT / "artifacts" / "tests" / "wifisync-bench"

RAW_SIZE = 24_824_576            # the owner's ILCE-6400 RAW (inferred, see above)
READ_US_PER_KIB = 89.6           # 2,172 ms / 24,242.75 KiB
CRC_US_PER_KIB = 30.2            # 732 ms / 24,242.75 KiB
YIELD_US = 6600                  # (9,745 - 2,172 - 732 - 6,213) ms / 95 chunks
RADIO_MBPS = RAW_SIZE / 9.745 / 1e6   # 2.55 MB/s
SNDBUF = 1 << 20                 # what the emulator's kernel grants (tcp_sndbuf); the camera's was not collected
MIB = 1 << 20

# Arm flags of build_wsl.sh (the mod), for the instruction count.
ARM_FLAGS = ["-mthumb", "-mcpu=cortex-a5", "-mno-unaligned-access", "-mfpu=vfpv3-d16",
             "-mfloat-abi=softfp", "-O2", "-ffreestanding", "-fno-builtin", "-nostdlib",
             "-fno-stack-protector", "-fno-tree-vectorize", "-fno-unwind-tables",
             "-fno-asynchronous-unwind-tables"]

CRC_DRIVER = r"""
#define _POSIX_C_SOURCE 200809L /* clock_gettime under -std=c11 on glibc */
#include "wifisync_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static ws_server s;
int main(int argc, char **argv) {
    uint32_t n = (uint32_t)atoi(argv[1]), i, crc = 0, rounds = 8;
    uint8_t *buf = malloc(n);
    struct timespec a, b;
    for (i = 0; i < n; i++) buf[i] = (uint8_t)(i * 2654435761u >> 24);
    ws_crc_init(&s);
    crc = ws_crc32(&s, buf, n);                         /* warm */
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (i = 0; i < rounds; i++) crc ^= ws_crc32(&s, buf, n);
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%.1f %08x\n", (double)n * rounds / 1e6 /
           ((double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9),
           ws_crc32(&s, buf, n));
    return 0;
}
"""

ARM_DRIVER = r"""
#include "wifisync_core.h"
static ws_server s;
static uint8_t buf[65536 + 4] __attribute__((aligned(8)));
volatile uint32_t bench_out[2];
void bench_fill(void) {
    uint32_t i;
    ws_crc_init(&s);
    for (i = 0; i < sizeof(buf); i++) buf[i] = (uint8_t)(i * 2654435761u >> 24);
}
void bench_aligned(void) { bench_out[0] = ws_crc32(&s, buf, 65536u); }
void bench_odd(void) { bench_out[1] = ws_crc32(&s, buf + 1, 65536u); }
"""


def cc() -> str | None:
    return os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc")


# ------------------------------------------------------------------ part 1

def crc_host(tmp: Path) -> dict:
    """MB/s here: informative only, a host compiler merges the byte loads
    itself where unaligned loads are allowed (not on the camera)."""
    if not cc():
        return {"skipped": "no host C compiler"}
    drv = tmp / "crc_bench.c"
    drv.write_text(CRC_DRIVER, encoding="utf-8")
    out = {}
    for name, extra in (("before", ["-DWS_CRC_NO_WORDS"]), ("after", [])):
        exe = tmp / f"crc_{name}"
        subprocess.run([cc(), "-std=c11", "-O2", f"-I{MOD}", *extra, "-o", str(exe),
                        str(MOD / "wifisync_core.c"), str(drv)], check=True)
        best, crc = 0.0, ""
        for _ in range(3):
            mbs, crc = subprocess.run([str(exe), str(RAW_SIZE)], check=True, capture_output=True,
                                      text=True).stdout.split()
            best = max(best, float(mbs))
        out[name] = {"mb_per_s": best, "crc32": crc}
    # Both builds against zlib on an odd length too (the tail bytes).
    small = 1_048_579
    want = f"{zlib.crc32(bytes((i * 2654435761 >> 24) & 0xFF for i in range(small))):08x}"
    tails = [subprocess.run([str(tmp / f"crc_{n}"), str(small)], check=True, capture_output=True,
                            text=True).stdout.split()[1] for n in ("before", "after")]
    out["same_crc"] = out["before"]["crc32"] == out["after"]["crc32"] and tails == [want, want]
    out["speedup"] = round(out["after"]["mb_per_s"] / out["before"]["mb_per_s"], 2)
    return out


def crc_arm(tmp: Path) -> dict:
    gcc = shutil.which("arm-linux-gnueabi-gcc")
    try:
        from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB, Uc
        from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_SP
    except ImportError:
        return {"skipped": "no unicorn"}
    if not gcc:
        return {"skipped": "no arm-linux-gnueabi-gcc"}
    drv = tmp / "arm_bench.c"
    drv.write_text(ARM_DRIVER, encoding="utf-8")
    res = {}
    for name, extra in (("before", ["-DWS_CRC_NO_WORDS"]), ("after", [])):
        objs = []
        for src in (MOD / "wifisync_core.c", drv):
            o = tmp / f"{name}_{src.stem}.o"
            subprocess.run([gcc, *ARM_FLAGS, *extra, f"-I{MOD}", "-c", str(src), "-o", str(o)], check=True)
            objs.append(str(o))
        elf = tmp / f"{name}.elf"
        subprocess.run(["arm-linux-gnueabi-ld", "--build-id=none", "-Ttext=0x40000000",
                        "-e", "bench_fill", *objs, "-o", str(elf)], check=True)
        syms = {}
        for line in subprocess.run(["arm-linux-gnueabi-nm", str(elf)], check=True, capture_output=True,
                                   text=True).stdout.splitlines():
            parts = line.split()
            if len(parts) == 3:
                syms[parts[2]] = int(parts[0], 16)
        img = tmp / f"{name}.bin"
        subprocess.run(["arm-linux-gnueabi-objcopy", "-O", "binary", str(elf), str(img)], check=True)
        data = img.read_bytes()
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        size = (len(data) + 0xFFFF) & ~0xFFFF
        mu.mem_map(0x40000000, max(size, 0x100000))
        mu.mem_write(0x40000000, data)
        mu.mem_map(0x50000000, 0x10000)
        count = [0]

        def hook(_uc, _addr, _size, _ud):
            count[0] += 1

        mu.hook_add(UC_HOOK_CODE, hook)

        def call(fn: str) -> int:
            mu.reg_write(UC_ARM_REG_SP, 0x5000F000)
            mu.reg_write(UC_ARM_REG_LR, 0x50000001)
            count[0] = 0
            mu.emu_start(syms[fn] | 1, 0x50000000)
            return count[0]

        call("bench_fill")
        aligned, odd = call("bench_aligned"), call("bench_odd")
        out = [int.from_bytes(mu.mem_read(syms["bench_out"] + 4 * i, 4), "little") for i in range(2)]
        res[name] = {"instr_per_byte": round(aligned / 65536, 3),
                     "instr_per_byte_unaligned_start": round(odd / 65536, 3),
                     "crc32": [f"{v:08x}" for v in out]}
    want = [zlib.crc32(bytes((i * 2654435761 >> 24) & 0xFF for i in range(65536 + 4))[o:o + 65536])
            for o in (0, 1)]
    res["same_crc"] = res["before"]["crc32"] == res["after"]["crc32"] == [f"{v:08x}" for v in want]
    res["fewer_instructions"] = round(1 - res["after"]["instr_per_byte"] / res["before"]["instr_per_byte"], 3)
    return res


# ------------------------------------------------------------------ part 2

class Radio:
    """One link shared by every download: bytes leave the phone's socket at
    `mbps` at most (the TCP window then holds the camera's send back). Up to
    50 ms of lateness is made up afterwards, so the client's own oversleeping
    does not count as a slower radio."""

    def __init__(self, mbps: float | None) -> None:
        self.rate = mbps * 1e6 if mbps else None
        self.lock = threading.Lock()
        self.next = time.monotonic()

    def take(self, n: int) -> None:
        if not self.rate:
            return
        with self.lock:
            now = time.monotonic()
            self.next = max(self.next, now - 0.05) + n / self.rate
            wait = self.next - now
        if wait > 0:
            time.sleep(wait)


def http(port: int, method: str, path: str, body: bytes = b"") -> tuple[int, bytes]:
    with socket.create_connection(("127.0.0.1", port), timeout=30) as s:
        head = f"{method} {path} HTTP/1.1\r\nHost: x\r\nConnection: close\r\n"
        if body:
            head += f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\n"
        s.sendall(head.encode() + b"\r\n" + body)
        data = b""
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    hdr, _, rest = data.partition(b"\r\n\r\n")
    return int(hdr.split()[1]), rest


def fetch(port: int, seq: int, radio: Radio) -> dict:
    """GET /file/<seq> through the radio, CRC on the fly, then POST /ack."""
    t0 = time.monotonic()
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, MIB)    # the app asks the same
    s.settimeout(60)
    s.connect(("127.0.0.1", port))
    s.sendall(f"GET /file/{seq} HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".encode())
    buf = bytearray(65536)
    view = memoryview(buf)
    head = b""
    while b"\r\n\r\n" not in head:
        n = s.recv_into(view)
        if not n:
            raise RuntimeError("no header")
        head += bytes(view[:n])
    first = time.monotonic() - t0
    hdr, _, body = head.partition(b"\r\n\r\n")
    lines = hdr.decode().split("\r\n")
    status = int(lines[0].split()[1])
    fields = {k.lower(): v.strip() for k, _, v in (ln.partition(":") for ln in lines[1:])}
    length = int(fields["content-length"])
    crc = zlib.crc32(body)
    got = len(body)
    radio.take(got)
    while got < length:
        n = s.recv_into(view)
        if not n:
            break
        crc = zlib.crc32(view[:n], crc)
        got += n
        radio.take(n)
    s.close()
    t1 = time.monotonic()
    ack_body = json.dumps({"size": got, "crc32": f"{crc:08x}"}).encode()
    ack_status, _ = http(port, "POST", f"/ack/{seq}", ack_body)
    return {"seq": seq, "status": status, "bytes": got, "complete": got == length,
            "first_byte_s": round(first, 3), "file_s": round(t1 - t0, 3),
            "ack_status": ack_status, "ack_s": round(time.monotonic() - t1, 3)}


def build_server(tmp: Path, crc_before: bool) -> Path:
    exe = tmp / ("wifisync_host_crc_before" if crc_before else "wifisync_host")
    if not exe.exists():
        subprocess.run([cc(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", f"-I{MOD}",
                        *(["-DWS_CRC_NO_WORDS"] if crc_before else []), "-o", str(exe),
                        str(MOD / "wifisync_core.c"), str(MOD / "wifisync_host.c")], check=True)
    return exe


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def scenario(tmp: Path, card: Path, files: int, name: str, radio_mbps: float | None,
             crc_us: float, crc_before: bool, parallel: int = 1) -> dict:
    exe = build_server(tmp, crc_before)
    port = free_port()
    log = open(tmp / f"server-{name}.log", "w")
    proc = subprocess.Popen([str(exe), "--root", str(card), "--port", str(port), "--duration", "0",
                             "--no-crc-step", "--sndbuf", str(SNDBUF),
                             "--emu-read-us-per-kib", str(round(READ_US_PER_KIB + crc_us)),
                             "--emu-yield-us", str(YIELD_US)],
                            stdout=subprocess.PIPE, stderr=log, text=True)
    try:
        assert "ready" in proc.stdout.readline()
        deadline = time.monotonic() + 20
        while True:                                     # discovery queues the files
            _, body = http(port, "GET", "/status")
            st = json.loads(body)
            if st.get("queue_len", 0) >= files or time.monotonic() > deadline:
                break
            time.sleep(0.2)
        radio = Radio(radio_mbps)
        t0 = time.monotonic()
        results: list[dict] = []
        if parallel == 1:
            for seq in range(1, files + 1):
                results.append(fetch(port, seq, radio))
        else:
            threads = []
            lock = threading.Lock()

            def run(seq: int) -> None:
                r = fetch(port, seq, radio)
                with lock:
                    results.append(r)

            for seq in range(1, files + 1):
                th = threading.Thread(target=run, args=(seq,))
                th.start()
                threads.append(th)
            for th in threads:
                th.join()
        wall = time.monotonic() - t0
        _, body = http(port, "GET", "/status")
        st = json.loads(body)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        log.close()
    total = sum(r["bytes"] for r in results)
    return {
        "name": name, "radio_mbps": round(radio_mbps, 2) if radio_mbps else None,
        "card_us_per_kib": READ_US_PER_KIB, "crc_us_per_kib": round(crc_us, 1),
        "crc_code": "before" if crc_before else "after", "parallel": parallel,
        "files": len(results), "all_ok": all(r["complete"] and r["ack_status"] == 200 for r in results),
        "wall_s": round(wall, 2), "mb_per_s": round(total / wall / 1e6, 2),
        "s_per_raw": round(wall * RAW_SIZE / max(1, total), 2),
        "status": {k: st.get(k) for k in ("xfer_kib", "xfer_read_ms", "xfer_crc_ms", "xfer_send_ms",
                                          "xfer_reads", "tcp_sndbuf", "files_served")},
        "per_file": sorted(results, key=lambda r: r["seq"]),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--files", type=int, default=3, help="RAWs per scenario (default 3)")
    ap.add_argument("--size", type=int, default=RAW_SIZE, help="bytes per RAW (default the owner's)")
    ap.add_argument("--crc-only", action="store_true")
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    receipt: dict = {"calibration": {"raw_bytes": RAW_SIZE, "serve_ms": 9745, "serve_read_ms": 2172,
                                     "serve_crc_ms": 732, "serve_send_ms": 6213,
                                     "radio_mb_per_s": round(RADIO_MBPS, 3)}}
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        host = receipt["crc_host"] = crc_host(tmp)
        if "skipped" in host:
            print("CRC on this host: skipped (%s)" % host["skipped"])
        else:
            print("CRC on this host (informative): before %.0f MB/s, after %.0f MB/s (x%.2f), same CRC: %s" % (
                host["before"]["mb_per_s"], host["after"]["mb_per_s"], host["speedup"], host["same_crc"]))
        receipt["crc_cortex_a5"] = crc_arm(tmp)
        arm = receipt["crc_cortex_a5"]
        if "skipped" in arm:
            print("CRC on the Cortex-A5 model: skipped (%s)" % arm["skipped"])
            ratio = 3.75 / 5.5                       # measured once, see wifisync_core.c
        else:
            print("CRC on the Cortex-A5 model: before %.3f, after %.3f Thumb instructions per byte "
                  "(-%.0f%%), same CRC: %s" % (arm["before"]["instr_per_byte"], arm["after"]["instr_per_byte"],
                                               100 * arm["fewer_instructions"], arm["same_crc"]))
            ratio = arm["after"]["instr_per_byte"] / arm["before"]["instr_per_byte"]
        crc_after_us = CRC_US_PER_KIB * ratio
        receipt["crc_after_us_per_kib"] = round(crc_after_us, 1)
        if not args.crc_only:
            card = tmp / "card"
            card.mkdir()
            for i in range(1, args.files + 1):
                (card / f"DSC{i:05d}.ARW").write_bytes(os.urandom(args.size))
            fast = 4 * RADIO_MBPS
            plan = [
                ("camera_as_measured", RADIO_MBPS, CRC_US_PER_KIB, True, 1),
                ("camera_crc_change", RADIO_MBPS, crc_after_us, False, 1),
                ("radio_x4_crc_before", fast, CRC_US_PER_KIB, True, 1),
                ("radio_x4_crc_after", fast, crc_after_us, False, 1),
                ("three_at_once", RADIO_MBPS, CRC_US_PER_KIB, True, args.files),
            ]
            receipt["scenarios"] = []
            print("\n%-22s %9s %8s %8s %8s  %s" % ("scenario", "radio", "MB/s", "s/RAW", "wall s",
                                                  "camera split read/crc/send ms"))
            for name, radio, crc_us, before, par in plan:
                r = scenario(tmp, card, args.files, name, radio, crc_us, before, par)
                receipt["scenarios"].append(r)
                st = r["status"]
                print("%-22s %6.2f MB/s %8.2f %8.2f %8.2f  %s/%s/%s%s" % (
                    name, r["radio_mbps"] or 0, r["mb_per_s"], r["s_per_raw"],
                    r["wall_s"], st["xfer_read_ms"], st["xfer_crc_ms"], st["xfer_send_ms"],
                    "" if r["all_ok"] else "  NOT ALL OK"))
                if par > 1:
                    for f in r["per_file"]:
                        print("    seq %d: first byte after %.1f s, done after %.1f s" % (
                            f["seq"], f["first_byte_s"], f["file_s"]))
    (OUT / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(f"\nreceipt: {OUT / 'receipt.json'}")
    ok = receipt["crc_host"].get("same_crc", True) and receipt["crc_cortex_a5"].get("same_crc", True) and all(
        s["all_ok"] for s in receipt.get("scenarios", []))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
