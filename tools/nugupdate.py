#!/usr/bin/env python3
"""
nugupdate.py: Host-side Web UI and CLI for mac68k-linux "Network Update" (NUGUPD v1).

Zero external dependencies (Python 3 standard library only).
Reads HD20_apps*.hda (FAT32) directly in pure Python — no hdiutil mounting needed.
Reads HD00_nugget_linux*.hda directly and diffs 16 KB chunks against the Mac.

Usage:
  python3 tools/nugupdate.py                                  # Launch local Web UI
  python3 tools/nugupdate.py gui [--port 8766]                # Launch local Web UI
  python3 tools/nugupdate.py discover                         # Find Macs on LAN
  python3 tools/nugupdate.py apps <host> [HD20_apps.hda]      # Diff & update apps
  python3 tools/nugupdate.py os <host> [HD00_nugget_linux.hda]# Diff, stage & flash OS
"""
import argparse
import http.server
import io
import json
import os
import socket
import socketserver
import struct
import sys
import tempfile
import threading
import time
import urllib.parse
import webbrowser
import zlib

DEFAULT_PORT = 4269
DEFAULT_WEB_PORT = 8766
CHUNK_SIZE = 16384
IO_CHUNK = 4096

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULT_OS_IMG = os.path.join(REPO_ROOT, "disk_images", "HD00_nugget_linux.hda")
DEFAULT_APPS_IMG = os.path.join(REPO_ROOT, "disk_images", "HD20_apps.hda")

SKIP_NAMES = {
    ".", "..", ".apps.idx", ".nugupdate.manifest", ".nugupd.tmp",
    ".nugxfer.tmp", ".DS_Store", ".Trashes", ".Spotlight-V100", ".fseventsd",
}


class NugUpdateError(Exception):
    pass


# ---- Pure-Python Read-Only FAT32 Image Parser ----

class Fat32Image:
    """Zero-dependency read-only FAT32 parser for HD20_apps*.hda images."""

    def __init__(self, data_or_path):
        if isinstance(data_or_path, (bytes, bytearray, memoryview)):
            self._buf = memoryview(data_or_path)
            self._fp = None
        else:
            self._fp = open(data_or_path, "rb")
            self._buf = None
        self._parse_geometry()

    def close(self):
        if self._fp is not None:
            self._fp.close()
            self._fp = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def _read_at(self, offset, length):
        if self._buf is not None:
            return bytes(self._buf[offset:offset + length])
        self._fp.seek(offset)
        return self._fp.read(length)

    def _parse_geometry(self):
        sec0 = self._read_at(0, 512)
        if len(sec0) < 512 or sec0[510:512] != b"\x55\xaa":
            raise NugUpdateError("Not a valid MBR/FAT32 disk image (missing 0x55AA signature)")

        # Check if sector 0 is directly a FAT32 VBR or an MBR with partition table
        part_off = 0
        if sec0[82:90] != b"FAT32   ":
            found = None
            for i in range(4):
                ent = sec0[446 + i * 16:446 + (i + 1) * 16]
                ptype = ent[4]
                lba_start = struct.unpack_from("<I", ent, 8)[0]
                if ptype in (0x0B, 0x0C, 0x0E) and lba_start > 0:
                    found = lba_start * 512
                    break
            if found is None:
                raise NugUpdateError("No FAT32 partition found in image")
            part_off = found

        vbr = self._read_at(part_off, 512)
        if len(vbr) < 512 or vbr[510:512] != b"\x55\xaa":
            raise NugUpdateError("Invalid FAT32 volume boot record")

        self.part_off = part_off
        self.bps = struct.unpack_from("<H", vbr, 11)[0]
        self.spc = vbr[13]
        self.reserved = struct.unpack_from("<H", vbr, 14)[0]
        self.num_fats = vbr[16]
        self.fat_sz = struct.unpack_from("<I", vbr, 36)[0]
        self.root_cluster = struct.unpack_from("<I", vbr, 44)[0]
        if self.bps != 512 or self.spc == 0 or self.fat_sz == 0:
            raise NugUpdateError("Unsupported FAT32 BPB geometry")

        self.cluster_bytes = self.bps * self.spc
        self.fat_off = self.part_off + self.reserved * self.bps
        self.data_off = self.fat_off + self.num_fats * self.fat_sz * self.bps
        self._fat_bytes = self._read_at(self.fat_off, self.fat_sz * self.bps)

    def _next_cluster(self, clus):
        off = clus * 4
        if off + 4 > len(self._fat_bytes):
            return 0x0FFFFFFF
        return struct.unpack_from("<I", self._fat_bytes, off)[0] & 0x0FFFFFFF

    def read_cluster_chain(self, start_clus, size=None):
        if start_clus < 2:
            return b""
        out = bytearray()
        clus = start_clus
        seen = 0
        max_clus = len(self._fat_bytes) // 4
        while 2 <= clus < 0x0FFFFFF8 and seen < max_clus:
            off = self.data_off + (clus - 2) * self.cluster_bytes
            chunk = self._read_at(off, self.cluster_bytes)
            if size is not None:
                rem = size - len(out)
                if rem <= 0:
                    break
                out.extend(chunk[:rem])
            else:
                out.extend(chunk)
            clus = self._next_cluster(clus)
            seen += 1
        return bytes(out)

    @staticmethod
    def _decode_sfn(raw_name, nt_res):
        base = raw_name[:8].decode("latin1").rstrip(" ")
        ext = raw_name[8:11].decode("latin1").rstrip(" ")
        if nt_res & 0x08:
            base = base.lower()
        if nt_res & 0x10:
            ext = ext.lower()
        return f"{base}.{ext}" if ext else base

    @staticmethod
    def _lfn_part(ent):
        raw = ent[1:11] + ent[14:26] + ent[28:32]
        chars = []
        for i in range(0, len(raw), 2):
            code = struct.unpack_from("<H", raw, i)[0]
            if code in (0x0000, 0xFFFF):
                break
            chars.append(chr(code))
        return "".join(chars)

    def list_files(self, include_hidden=False):
        """Return dict: relpath -> {'size': int, 'crc': str, 'cluster': int}."""
        files = {}

        def walk(cluster, prefix):
            raw = self.read_cluster_chain(cluster)
            lfn_parts = []
            for off in range(0, len(raw), 32):
                ent = raw[off:off + 32]
                if len(ent) < 32 or ent[0] == 0x00:
                    break
                if ent[0] == 0xE5:
                    lfn_parts.clear()
                    continue
                attr = ent[11]
                if attr == 0x0F:
                    lfn_parts.append(self._lfn_part(ent))
                    continue
                if attr & 0x08:  # Volume label
                    lfn_parts.clear()
                    continue
                if lfn_parts:
                    name = "".join(reversed(lfn_parts))
                    lfn_parts.clear()
                else:
                    name = self._decode_sfn(ent[0:11], ent[12])

                if not name or name in SKIP_NAMES or name.startswith("._"):
                    continue
                if not include_hidden and name.startswith("."):
                    continue

                hi = struct.unpack_from("<H", ent, 20)[0]
                lo = struct.unpack_from("<H", ent, 26)[0]
                clus = (hi << 16) | lo
                size = struct.unpack_from("<I", ent, 28)[0]
                rel = f"{prefix}/{name}" if prefix else name

                if attr & 0x10:  # Directory
                    if clus >= 2:
                        walk(clus, rel)
                else:
                    data = self.read_cluster_chain(clus, size=size)
                    crc = f"{zlib.crc32(data) & 0xffffffff:08x}"
                    files[rel] = {
                        "size": size,
                        "crc": crc,
                        "cluster": clus,
                    }

        walk(self.root_cluster, "")
        return files

    def read_file(self, meta):
        return self.read_cluster_chain(meta["cluster"], size=meta["size"])


# ---- HD00 Image Validation & Chunk Hashing ----

def validate_hd00_image(path):
    """Validate Apple DDM + APM header on an HD00 .hda file and return (size, chunk_crcs)."""
    size = os.path.getsize(path)
    if size < 100 * 512 or size % 512 != 0:
        raise NugUpdateError("HD00 image must be a multiple of 512 bytes and at least 50 KB")
    with open(path, "rb") as fp:
        ddm = fp.read(512)
        pm1 = fp.read(512)
        if ddm[:2] != b"ER":
            raise NugUpdateError("Not a valid HD00 .hda image (missing Apple DDM 'ER' signature)")
        if pm1[:2] != b"PM":
            raise NugUpdateError("Not a valid HD00 .hda image (missing Apple Partition Map 'PM')")
        fp.seek(0)
        hashes = []
        while True:
            buf = fp.read(CHUNK_SIZE)
            if not buf:
                break
            hashes.append(f"{zlib.crc32(buf) & 0xffffffff:08x}")
    return size, hashes


# ---- UDP Discovery & NUGUPD v1 TCP Client ----

def discover_macs(port=DEFAULT_PORT, timeout=1.5):
    """Broadcast UDP NUGUPD? and collect replies from Macs on the LAN."""
    found = {}
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        sock.settimeout(0.25)
        for target in ("255.255.255.255", "127.0.0.1"):
            try:
                sock.sendto(b"NUGUPD?\n", (target, port))
            except OSError:
                pass
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                data, addr = sock.recvfrom(512)
            except socket.timeout:
                continue
            except OSError:
                break
            line = data.decode("utf-8", errors="replace").strip()
            if not line.startswith("NUGUPD! "):
                continue
            parts = line.split()
            if len(parts) >= 5:
                ip = addr[0]
                found[ip] = {
                    "ip": ip,
                    "hostname": parts[1],
                    "arch": parts[2],
                    "port": int(parts[3]),
                    "pin_required": parts[4] == "1",
                }
    finally:
        sock.close()
    return list(found.values())


class NugUpdateClient:
    """Persistent TCP client for NUGUPD v1."""

    def __init__(self, host, port=DEFAULT_PORT, pin=None, timeout=120.0):
        self.host = host
        self.port = int(port)
        self.pin = pin
        self.timeout = timeout
        self.sock = None
        self.rfile = None
        self.info = {}

    def connect(self):
        self.sock = socket.create_connection((self.host, self.port), timeout=15.0)
        self.sock.settimeout(self.timeout)
        self.rfile = self.sock.makefile("rb", buffering=0)
        try:
            resp = self._cmd("HELLO")
            parts = resp.split()
            if len(parts) < 6 or parts[0] != "OK" or parts[1] != "NUGUPD":
                raise NugUpdateError(f"Unexpected HELLO reply: {resp}")
            self.info = {
                "version": int(parts[2]),
                "arch": parts[3],
                "hostname": parts[4],
                "pin_required": parts[5] == "1",
            }
            if self.info["pin_required"]:
                if not self.pin:
                    raise NugUpdateError("PIN required by Mac")
                auth_resp = self._cmd(f"AUTH {self.pin}")
                if not auth_resp.startswith("OK"):
                    raise NugUpdateError(f"Authentication failed: {auth_resp}")
            return self.info
        except Exception:
            self.close()
            raise

    def close(self):
        if self.sock:
            try:
                self._send_line("QUIT")
            except OSError:
                pass
            try:
                self.rfile.close()
            except Exception:
                pass
            try:
                self.sock.close()
            except Exception:
                pass
            self.sock = None
            self.rfile = None

    def __enter__(self):
        self.connect()
        return self

    def __exit__(self, *exc):
        self.close()

    def _send_line(self, line):
        self.sock.sendall((line + "\n").encode("utf-8"))

    def _read_line(self):
        buf = bytearray()
        while True:
            ch = self.rfile.read(1)
            if not ch:
                raise NugUpdateError("Connection closed by Mac")
            if ch == b"\n":
                return buf.decode("utf-8", errors="replace").rstrip("\r")
            buf.extend(ch)
            if len(buf) > 4096:
                raise NugUpdateError("Response line too long")

    def _cmd(self, line):
        self._send_line(line)
        resp = self._read_line()
        if resp.startswith("ERR "):
            raise NugUpdateError(resp[4:])
        return resp

    # -- Apps commands --

    def apps_manifest(self, verify=False, include_hidden=False):
        if include_hidden and verify:
            cmd = "APPS_MANIFEST all verify"
        elif include_hidden:
            cmd = "APPS_MANIFEST all"
        elif verify:
            cmd = "APPS_MANIFEST verify"
        else:
            cmd = "APPS_MANIFEST"
        resp = self._cmd(cmd)
        parts = resp.split()
        if len(parts) < 2 or parts[0] != "OK":
            raise NugUpdateError(f"Bad APPS_MANIFEST reply: {resp}")
        count = int(parts[1])
        out = {}
        for _ in range(count):
            line = self._read_line()
            cols = line.split("\t", 2)
            if len(cols) == 3:
                out[cols[2]] = {"crc": cols[0].lower(), "size": int(cols[1])}
        return out

    def app_put(self, relpath, data, mode=0o755):
        resp = self._cmd(f"APP_PUT {len(data)} {mode & 0o777:o} {relpath}")
        if resp != "READY":
            raise NugUpdateError(f"Expected READY, got: {resp}")
        off = 0
        while off < len(data):
            self.sock.sendall(data[off:off + IO_CHUNK])
            off += IO_CHUNK
        ok_line = self._read_line()
        if ok_line.startswith("ERR "):
            raise NugUpdateError(ok_line[4:])
        if not ok_line.startswith("OK "):
            raise NugUpdateError(f"Unexpected APP_PUT reply: {ok_line}")
        remote_crc = ok_line[3:].strip().lower()
        local_crc = f"{zlib.crc32(data) & 0xffffffff:08x}"
        if remote_crc != local_crc:
            raise NugUpdateError(f"CRC mismatch on {relpath}: mac={remote_crc} host={local_crc}")
        return local_crc

    def app_rm(self, relpath):
        self._cmd(f"APP_RM {relpath}")

    def apps_finish(self):
        self._cmd("APPS_FINISH")

    # -- OS commands --

    def os_info(self):
        resp = self._cmd("OS_INFO")
        parts = resp.split()
        if len(parts) < 6 or parts[0] != "OK":
            raise NugUpdateError(f"Bad OS_INFO reply: {resp}")
        return {
            "total_bytes": int(parts[1]),
            "base_block": int(parts[2]),
            "hfs_blocks": int(parts[3]),
            "ro": parts[4] == "1",
            "chunk_size": int(parts[5]),
        }

    def os_hashes(self, force=False):
        cmd = "OS_HASHES force" if force else "OS_HASHES"
        resp = self._cmd(cmd)
        parts = resp.split()
        if len(parts) < 3 or parts[0] != "OK":
            raise NugUpdateError(f"Bad OS_HASHES reply: {resp}")
        count = int(parts[1])
        source = parts[2]
        hashes = [self._read_line().strip().lower() for _ in range(count)]
        return hashes, source

    def os_stage_begin(self, num_chunks, image_size):
        self._cmd(f"OS_STAGE_BEGIN {num_chunks} {image_size}")

    def os_stage_chunk(self, chunk_idx, data):
        crc = f"{zlib.crc32(data) & 0xffffffff:08x}"
        resp = self._cmd(f"OS_STAGE_CHUNK {chunk_idx} {len(data)} {crc}")
        if resp != "READY":
            raise NugUpdateError(f"Expected READY, got: {resp}")
        off = 0
        while off < len(data):
            self.sock.sendall(data[off:off + IO_CHUNK])
            off += IO_CHUNK
        ok_line = self._read_line()
        if ok_line.startswith("ERR "):
            raise NugUpdateError(ok_line[4:])
        if not ok_line.startswith("OK "):
            raise NugUpdateError(f"Unexpected OS_STAGE_CHUNK reply: {ok_line}")

    def os_commit(self):
        resp = self._cmd("OS_COMMIT")
        if not resp.startswith("OK"):
            raise NugUpdateError(f"OS_COMMIT failed: {resp}")
        # Mac closes connection and applies update + reboots
        try:
            self.rfile.close()
        except Exception:
            pass
        try:
            self.sock.close()
        except Exception:
            pass
        self.sock = None
        self.rfile = None

    def sync(self):
        self._cmd("SYNC")


# ---- Local Web UI Server ----

WEB_UI_HTML = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Network Update — mac68k-linux</title>
<style>
  :root {
    --bg: #eef0f2;
    --card: #ffffff;
    --ink: #111111;
    --muted: #5a6068;
    --line: #1a1a1a;
    --soft: #d9dde2;
    --ok: #1b6e35;
    --warn: #8a4b00;
    --del: #a01818;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0; font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: var(--bg); color: var(--ink); font-size: 14px;
  }
  header {
    background: var(--card); border-bottom: 2px solid var(--line);
    padding: 12px 18px; display: flex; flex-wrap: wrap; gap: 10px; align-items: center;
  }
  .brand { font-weight: 800; font-size: 16px; display: flex; align-items: center; gap: 8px; }
  .badge {
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 11px;
    padding: 2px 7px; border: 1px solid var(--line); border-radius: 3px; background: #f5f5f5;
  }
  .conn-bar { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; flex: 1; }
  input, select, button {
    font: inherit; border: 1.5px solid var(--line); border-radius: 4px;
    padding: 5px 10px; background: #fff; color: var(--ink);
  }
  button { cursor: pointer; font-weight: 600; }
  button:hover { background: #f0f0f0; }
  button.primary { background: #111; color: #fff; }
  button.primary:hover { background: #333; }
  button.danger { background: #a01818; color: #fff; border-color: #a01818; }
  button:disabled { opacity: 0.45; cursor: not-allowed; }
  .grid {
    max-width: 1120px; margin: 20px auto; padding: 0 18px;
    display: grid; grid-template-columns: repeat(auto-fit, minmax(420px, 1fr)); gap: 18px;
  }
  .card {
    background: var(--card); border: 1.5px solid var(--line); border-radius: 6px;
    padding: 18px; display: flex; flex-direction: column; gap: 12px;
  }
  .card h2 { margin: 0; font-size: 17px; display: flex; justify-content: space-between; align-items: center; }
  .sub { color: var(--muted); font-size: 13px; margin: 0; }
  .btn-row { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
  .summary {
    border: 1px solid var(--soft); background: #f8f9fb; border-radius: 4px;
    padding: 10px 12px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12.5px;
    line-height: 1.5;
  }
  .diff-list {
    max-height: 260px; overflow-y: auto; border: 1px solid var(--soft); border-radius: 4px;
  }
  .diff-list table { width: 100%; border-collapse: collapse; font-size: 12.5px; }
  .diff-list th, .diff-list td { padding: 6px 8px; border-bottom: 1px solid var(--soft); text-align: left; }
  .diff-list th { background: #f4f5f7; position: sticky; top: 0; }
  .pill {
    display: inline-block; padding: 1px 6px; border-radius: 3px; font-weight: 700; font-size: 11px;
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  }
  .pill.new { background: #dff5e5; color: var(--ok); }
  .pill.upd { background: #e3ecff; color: #1648a0; }
  .pill.del { background: #fde4e4; color: var(--del); }
  .bar { height: 10px; border: 1px solid var(--line); border-radius: 3px; background: #fff; overflow: hidden; }
  .bar > div { height: 100%; background: #111; width: 0%; transition: width .15s; }
  .log-box {
    max-width: 1120px; margin: 0 auto 24px; padding: 0 18px;
  }
  .log-inner {
    background: var(--card); border: 1.5px solid var(--line); border-radius: 6px;
    padding: 10px 14px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px;
    min-height: 54px; max-height: 140px; overflow-y: auto; white-space: pre-wrap;
  }
</style>
</head>
<body>
<header>
  <div class="brand">Network Update <span class="badge" id="macBadge">Disconnected</span></div>
  <div class="conn-bar">
    <button id="scanBtn">Scan LAN</button>
    <select id="discovered" style="display:none"></select>
    <input id="hostInput" placeholder="Mac IP (e.g. 192.168.1.250)" size="18">
    <input id="portInput" value="4269" size="5" title="Port">
    <input id="pinInput" placeholder="PIN" size="6" maxlength="8">
    <button id="connBtn" class="primary">Connect</button>
  </div>
</header>

<div class="grid">
  <!-- Card 1: OS Update -->
  <section class="card">
    <h2>Update OS <span class="badge">HD00 → Reboots Mac</span></h2>
    <p class="sub">Choose an <code>HD00_nugget_linux.hda</code> image. Only changed 16 KB blocks are staged to <code>/root</code>, verified, flashed to HD00, and rebooted.</p>
    <div class="btn-row">
      <button id="pickOsBtn" class="primary" disabled>Update OS (Choose .hda)</button>
      <button id="defaultOsBtn" style="display:none" disabled>Use disk_images/HD00</button>
      <input type="file" id="osFileInput" accept=".hda,.dsk,.img" style="display:none">
    </div>
    <div class="summary" id="osSummary">Connect to your Mac, then choose an HD00 .hda image to compare.</div>
    <div class="bar"><div id="osBar"></div></div>
    <div class="btn-row">
      <button id="applyOsBtn" class="primary" disabled>Stage, Apply OS &amp; Reboot</button>
    </div>
  </section>

  <!-- Card 2: Apps Update -->
  <section class="card">
    <h2>Add / Update Apps <span class="badge">HD20 → Live, No Reboot</span></h2>
    <p class="sub">Choose an <code>HD20_apps.hda</code> image. Only new or changed apps (by CRC32 hash) are uploaded, then NugDesk refreshes immediately.</p>
    <div class="btn-row">
      <button id="pickAppsBtn" class="primary" disabled>Add / Update Apps (Choose .hda)</button>
      <button id="defaultAppsBtn" style="display:none" disabled>Use disk_images/HD20</button>
      <input type="file" id="appsFileInput" accept=".hda,.img" style="display:none">
    </div>
    <label style="font-size:12.5px;display:flex;align-items:center;gap:6px">
      <input type="checkbox" id="includeNugcc"> Include <code>.nugcc/</code> toolchain (~1200 files, slower scan)
    </label>
    <div class="summary" id="appsSummary">Connect to your Mac, then choose an HD20_apps.hda image to compare.</div>
    <div class="diff-list" id="appsDiffWrap" style="display:none">
      <table>
        <thead><tr><th style="width:28px"></th><th style="width:68px">Status</th><th>App / Path</th><th style="width:80px">Size</th></tr></thead>
        <tbody id="appsDiffRows"></tbody>
      </table>
    </div>
    <div class="bar"><div id="appsBar"></div></div>
    <div class="btn-row">
      <button id="applyAppsBtn" class="primary" disabled>Apply Selected App Updates</button>
    </div>
  </section>
</div>

<div class="log-box">
  <div class="log-inner" id="logBox">Ready. Launch "Network Update" on your Mac, then click Scan LAN or Connect.</div>
</div>

<script>
const $ = id => document.getElementById(id);
const state = {
  connected: false,
  osPlan: null,
  appsPlan: null,
  hasDefaultOs: false,
  hasDefaultApps: false,
};

function log(msg) {
  const box = $("logBox");
  const ts = new Date().toLocaleTimeString();
  box.textContent = `[${ts}] ${msg}\n` + box.textContent;
}

function fmtSize(n) {
  if (n >= 1048576) return (n / 1048576).toFixed(2) + " MB";
  if (n >= 1024) return (n / 1024).toFixed(1) + " KB";
  return n + " B";
}

async function api(url, opts) {
  const res = await fetch(url, opts);
  const data = await res.json();
  if (!res.ok || data.error) throw new Error(data.error || ("HTTP " + res.status));
  return data;
}

function setConnectedUI(on, info) {
  state.connected = on;
  $("connBtn").textContent = on ? "Disconnect" : "Connect";
  $("macBadge").textContent = on ? `${info.hostname} (${info.arch})` : "Disconnected";
  $("pickOsBtn").disabled = !on;
  $("pickAppsBtn").disabled = !on;
  $("defaultOsBtn").disabled = !on;
  $("defaultAppsBtn").disabled = !on;
  if (!on) {
    state.osPlan = null;
    state.appsPlan = null;
    $("applyOsBtn").disabled = true;
    $("applyAppsBtn").disabled = true;
  }
}

async function initDefaults() {
  try {
    const res = await api("/api/defaults");
    if (res.os_exists) {
      state.hasDefaultOs = true;
      $("defaultOsBtn").style.display = "";
    }
    if (res.apps_exists) {
      state.hasDefaultApps = true;
      $("defaultAppsBtn").style.display = "";
    }
  } catch (e) {}
}

async function scanLAN() {
  log("Scanning LAN for Network Update (UDP 4269)...");
  try {
    const res = await api("/api/discover");
    const sel = $("discovered");
    sel.innerHTML = "";
    if (!res.macs.length) {
      sel.style.display = "none";
      log("No Macs found. Check Network Update is open and started.");
      return;
    }
    for (const m of res.macs) {
      const opt = document.createElement("option");
      opt.value = JSON.stringify(m);
      opt.textContent = `${m.hostname} (${m.ip}:${m.port}${m.pin_required ? ", PIN" : ""})`;
      sel.appendChild(opt);
    }
    sel.style.display = "";
    $("hostInput").value = res.macs[0].ip;
    $("portInput").value = res.macs[0].port;
    log(`Found ${res.macs.length} Mac(s).`);
  } catch (e) {
    log("Scan error: " + e.message);
  }
}

$("discovered").onchange = e => {
  const m = JSON.parse(e.target.value);
  $("hostInput").value = m.ip;
  $("portInput").value = m.port;
};

async function toggleConnect() {
  if (state.connected) {
    await api("/api/disconnect", { method: "POST" });
    setConnectedUI(false);
    log("Disconnected.");
    return;
  }
  const host = $("hostInput").value.trim();
  const port = parseInt($("portInput").value, 10) || 4269;
  const pin = $("pinInput").value.trim();
  if (!host) { log("Enter a Mac IP address first."); return; }
  log(`Connecting to ${host}:${port}...`);
  try {
    const res = await api("/api/connect", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ host, port, pin })
    });
    setConnectedUI(true, res.info);
    log(`Connected to ${res.info.hostname} (${res.info.arch}).`);
  } catch (e) {
    log("Connect failed: " + e.message);
  }
}

// ---- OS Update ----

async function analyzeOS(fileObj, useDefault) {
  $("osSummary").textContent = "Analyzing HD00 image and comparing chunk hashes with Mac...";
  $("applyOsBtn").disabled = true;
  $("osBar").style.width = "0%";
  try {
    let res;
    if (useDefault) {
      res = await api("/api/os/analyze?default=1", { method: "POST" });
    } else {
      res = await api("/api/os/analyze?name=" + encodeURIComponent(fileObj.name), {
        method: "POST",
        body: fileObj
      });
    }
    state.osPlan = res;
    const pctSaved = res.total_chunks > 0
      ? Math.round(((res.total_chunks - res.changed_chunks) / res.total_chunks) * 100)
      : 0;
    $("osSummary").textContent =
      `Image: ${res.name} (${fmtSize(res.image_size)})\n` +
      `Mac HD00: ${fmtSize(res.mac_hd0_bytes)} (${res.hash_source} hashes)\n` +
      `Diff: ${res.changed_chunks} / ${res.total_chunks} chunks changed ` +
      `(${fmtSize(res.transfer_bytes)} to transfer, ${pctSaved}% skipped)`;
    $("applyOsBtn").disabled = res.changed_chunks === 0;
    if (res.changed_chunks === 0) log("OS is already up to date (0 chunks changed).");
    else log(`OS diff ready: ${res.changed_chunks} changed chunks (${fmtSize(res.transfer_bytes)}).`);
  } catch (e) {
    $("osSummary").textContent = "Error: " + e.message;
    log("OS analyze failed: " + e.message);
  }
}

async function applyOS() {
  if (!state.osPlan) return;
  if (!confirm(`Stage ${state.osPlan.changed_chunks} changed chunks (${fmtSize(state.osPlan.transfer_bytes)}) to Mac, flash HD00, and reboot?`))
    return;
  $("applyOsBtn").disabled = true;
  $("pickOsBtn").disabled = true;
  $("osBar").style.width = "10%";
  log("Staging changed OS chunks to Mac /root...");
  const poll = setInterval(async () => {
    try {
      const st = await api("/api/status");
      if (st.os_total > 0) {
        const pct = Math.round((st.os_done / st.os_total) * 100);
        $("osBar").style.width = pct + "%";
        $("osSummary").textContent = st.os_msg;
      }
    } catch (e) {}
  }, 400);
  try {
    const res = await api("/api/os/apply", { method: "POST" });
    clearInterval(poll);
    $("osBar").style.width = "100%";
    $("osSummary").textContent = res.message;
    log(res.message);
    setConnectedUI(false);
  } catch (e) {
    clearInterval(poll);
    $("osSummary").textContent = "OS Update failed: " + e.message;
    log("OS Update failed: " + e.message);
    $("applyOsBtn").disabled = false;
    $("pickOsBtn").disabled = false;
  }
}

// ---- Apps Update ----

function renderAppsDiff() {
  const p = state.appsPlan;
  if (!p) return;
  const incNugcc = $("includeNugcc").checked;
  const filterFn = item => incNugcc || !item.rel.startsWith(".nugcc/");
  const add = p.added.filter(filterFn);
  const upd = p.updated.filter(filterFn);
  const rem = p.removed.filter(filterFn);
  const same = p.unchanged.filter(filterFn);

  const bytes = [...add, ...upd].reduce((a, b) => a + b.size, 0);
  $("appsSummary").textContent =
    `Image: ${p.name}\n` +
    `New: ${add.length} | Updated: ${upd.length} | Unchanged (skipped): ${same.length} | Only on Mac: ${rem.length}\n` +
    `Transfer size: ${fmtSize(bytes)}`;

  const tbody = $("appsDiffRows");
  tbody.innerHTML = "";
  const rows = [
    ...add.map(x => ({ ...x, kind: "new", checked: true })),
    ...upd.map(x => ({ ...x, kind: "upd", checked: true })),
    ...rem.map(x => ({ ...x, kind: "del", checked: false })),
  ];
  if (!rows.length) {
    $("appsDiffWrap").style.display = "none";
    $("applyAppsBtn").disabled = true;
    return;
  }
  $("appsDiffWrap").style.display = "";
  for (const r of rows) {
    const tr = document.createElement("tr");
    const cb = document.createElement("input");
    cb.type = "checkbox";
    cb.checked = r.checked;
    cb.dataset.kind = r.kind;
    cb.dataset.rel = r.rel;
    const td0 = document.createElement("td"); td0.appendChild(cb);
    const td1 = document.createElement("td");
    td1.innerHTML = r.kind === "new" ? '<span class="pill new">NEW</span>'
      : r.kind === "upd" ? '<span class="pill upd">UPDATE</span>'
      : '<span class="pill del">MAC ONLY</span>';
    const td2 = document.createElement("td"); td2.textContent = r.rel;
    const td3 = document.createElement("td"); td3.textContent = fmtSize(r.size);
    tr.append(td0, td1, td2, td3);
    tbody.appendChild(tr);
  }
  $("applyAppsBtn").disabled = false;
}

async function analyzeApps(fileObj, useDefault) {
  const incHidden = $("includeNugcc").checked ? "1" : "0";
  $("appsSummary").textContent = "Parsing HD20_apps.hda (FAT32) and comparing CRC32 hashes with Mac...";
  $("applyAppsBtn").disabled = true;
  $("appsDiffWrap").style.display = "none";
  $("appsBar").style.width = "0%";
  try {
    let res;
    if (useDefault) {
      res = await api("/api/apps/analyze?default=1&hidden=" + incHidden, { method: "POST" });
    } else {
      res = await api("/api/apps/analyze?hidden=" + incHidden + "&name=" + encodeURIComponent(fileObj.name), {
        method: "POST",
        body: fileObj
      });
    }
    state.appsPlan = res;
    renderAppsDiff();
    log(`Apps diff ready (${res.added.length} new, ${res.updated.length} updated, ${res.unchanged.length} unchanged).`);
  } catch (e) {
    $("appsSummary").textContent = "Error: " + e.message;
    log("Apps analyze failed: " + e.message);
  }
}

async function applyApps() {
  const uploads = [];
  const deletes = [];
  document.querySelectorAll("#appsDiffRows input[type=checkbox]:checked").forEach(cb => {
    if (cb.dataset.kind === "del") deletes.push(cb.dataset.rel);
    else uploads.push(cb.dataset.rel);
  });
  if (!uploads.length && !deletes.length) {
    log("Nothing selected to apply.");
    return;
  }
  $("applyAppsBtn").disabled = true;
  $("appsBar").style.width = "5%";
  log(`Applying ${uploads.length} upload(s) and ${deletes.length} removal(s)...`);
  const poll = setInterval(async () => {
    try {
      const st = await api("/api/status");
      if (st.apps_total > 0) {
        $("appsBar").style.width = Math.round((st.apps_done / st.apps_total) * 100) + "%";
        $("appsSummary").textContent = st.apps_msg;
      }
    } catch (e) {}
  }, 300);
  try {
    const res = await api("/api/apps/apply", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ uploads, deletes })
    });
    clearInterval(poll);
    $("appsBar").style.width = "100%";
    $("appsSummary").textContent = res.message;
    log(res.message);
    $("appsDiffWrap").style.display = "none";
  } catch (e) {
    clearInterval(poll);
    $("appsSummary").textContent = "Apps update failed: " + e.message;
    log("Apps update failed: " + e.message);
    $("applyAppsBtn").disabled = false;
  }
}

$("scanBtn").onclick = scanLAN;
$("connBtn").onclick = toggleConnect;
$("pickOsBtn").onclick = () => $("osFileInput").click();
$("osFileInput").onchange = e => { if (e.target.files[0]) analyzeOS(e.target.files[0], false); e.target.value = ""; };
$("defaultOsBtn").onclick = () => analyzeOS(null, true);
$("applyOsBtn").onclick = applyOS;

$("pickAppsBtn").onclick = () => $("appsFileInput").click();
$("appsFileInput").onchange = e => { if (e.target.files[0]) analyzeApps(e.target.files[0], false); e.target.value = ""; };
$("defaultAppsBtn").onclick = () => analyzeApps(null, true);
$("includeNugcc").onchange = renderAppsDiff;
$("applyAppsBtn").onclick = applyApps;

initDefaults();
</script>
</body>
</html>
"""


class WebSession:
    def __init__(self):
        self.lock = threading.Lock()
        self.client = None
        self.os_tmp = None
        self.os_path = None
        self.os_name = None
        self.os_size = 0
        self.os_changed_indices = []
        self.apps_tmp = None
        self.apps_path = None
        self.apps_name = None
        self.apps_files = {}
        self.progress = {
            "os_done": 0, "os_total": 0, "os_msg": "",
            "apps_done": 0, "apps_total": 0, "apps_msg": "",
        }

    def disconnect(self):
        if self.client:
            self.client.close()
            self.client = None

    def set_os_file(self, path, name, is_tmp):
        if self.os_tmp and os.path.exists(self.os_tmp):
            try:
                os.unlink(self.os_tmp)
            except OSError:
                pass
        self.os_tmp = path if is_tmp else None
        self.os_path = path
        self.os_name = name

    def set_apps_file(self, path, name, is_tmp):
        if self.apps_tmp and os.path.exists(self.apps_tmp):
            try:
                os.unlink(self.apps_tmp)
            except OSError:
                pass
        self.apps_tmp = path if is_tmp else None
        self.apps_path = path
        self.apps_name = name


def make_handler(session):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code, obj):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _read_body_to_tempfile(self):
            length = int(self.headers.get("Content-Length", "0"))
            fd, tmp_path = tempfile.mkstemp(prefix="nugupd_", suffix=".hda")
            with os.fdopen(fd, "wb") as out:
                rem = length
                while rem > 0:
                    chunk = self.rfile.read(min(65536, rem))
                    if not chunk:
                        break
                    out.write(chunk)
                    rem -= len(chunk)
            return tmp_path

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path == "/":
                body = WEB_UI_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            if parsed.path == "/api/defaults":
                self._send_json(200, {
                    "os_exists": os.path.isfile(DEFAULT_OS_IMG),
                    "apps_exists": os.path.isfile(DEFAULT_APPS_IMG),
                })
                return
            if parsed.path == "/api/discover":
                self._send_json(200, {"macs": discover_macs()})
                return
            if parsed.path == "/api/status":
                self._send_json(200, dict(session.progress))
                return
            self._send_json(404, {"error": "not found"})

        def do_POST(self):
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            try:
                if parsed.path == "/api/connect":
                    length = int(self.headers.get("Content-Length", "0"))
                    req = json.loads(self.rfile.read(length).decode("utf-8"))
                    with session.lock:
                        session.disconnect()
                        cli = NugUpdateClient(req["host"], req.get("port", DEFAULT_PORT), req.get("pin"))
                        info = cli.connect()
                        session.client = cli
                    self._send_json(200, {"info": info})
                    return

                if parsed.path == "/api/disconnect":
                    with session.lock:
                        session.disconnect()
                    self._send_json(200, {"ok": True})
                    return

                if parsed.path == "/api/os/analyze":
                    use_default = qs.get("default", ["0"])[0] == "1"
                    if use_default:
                        path = DEFAULT_OS_IMG
                        name = os.path.basename(path)
                        is_tmp = False
                    else:
                        path = self._read_body_to_tempfile()
                        name = qs.get("name", ["HD00.hda"])[0]
                        is_tmp = True

                    img_size, local_hashes = validate_hd00_image(path)
                    with session.lock:
                        if not session.client:
                            raise NugUpdateError("Not connected to Mac")
                        info = session.client.os_info()
                        if info["ro"]:
                            raise NugUpdateError("Mac HD00 is read-only")
                        if img_size > info["total_bytes"]:
                            raise NugUpdateError(
                                f"Image ({img_size} B) is larger than Mac HD00 ({info['total_bytes']} B)"
                            )
                        mac_hashes, source = session.client.os_hashes()
                        changed = [
                            i for i, h in enumerate(local_hashes)
                            if i >= len(mac_hashes) or mac_hashes[i] != h
                        ]
                        session.set_os_file(path, name, is_tmp)
                        session.os_size = img_size
                        session.os_changed_indices = changed
                        transfer_bytes = sum(
                            min(CHUNK_SIZE, img_size - i * CHUNK_SIZE) for i in changed
                        )
                    self._send_json(200, {
                        "name": name,
                        "image_size": img_size,
                        "mac_hd0_bytes": info["total_bytes"],
                        "hash_source": source,
                        "total_chunks": len(local_hashes),
                        "changed_chunks": len(changed),
                        "transfer_bytes": transfer_bytes,
                    })
                    return

                if parsed.path == "/api/os/apply":
                    with session.lock:
                        if not session.client or not session.os_path:
                            raise NugUpdateError("No OS update staged")
                        changed = list(session.os_changed_indices)
                        img_size = session.os_size
                        session.progress["os_done"] = 0
                        session.progress["os_total"] = len(changed)
                        session.progress["os_msg"] = f"Staging 0 / {len(changed)} chunks..."
                        session.client.os_stage_begin(len(changed), img_size)
                        with open(session.os_path, "rb") as fp:
                            for n, idx in enumerate(changed, 1):
                                fp.seek(idx * CHUNK_SIZE)
                                want = min(CHUNK_SIZE, img_size - idx * CHUNK_SIZE)
                                data = fp.read(want)
                                session.client.os_stage_chunk(idx, data)
                                session.progress["os_done"] = n
                                session.progress["os_msg"] = f"Staged {n} / {len(changed)} chunks..."
                        session.progress["os_msg"] = "Committing to HD00 & rebooting Mac..."
                        session.client.os_commit()
                        session.client = None
                    self._send_json(200, {
                        "message": f"Staged {len(changed)} chunks OK. Mac is flashing HD00 and rebooting now!"
                    })
                    return

                if parsed.path == "/api/apps/analyze":
                    use_default = qs.get("default", ["0"])[0] == "1"
                    include_hidden = qs.get("hidden", ["0"])[0] == "1"
                    if use_default:
                        path = DEFAULT_APPS_IMG
                        name = os.path.basename(path)
                        is_tmp = False
                    else:
                        path = self._read_body_to_tempfile()
                        name = qs.get("name", ["HD20_apps.hda"])[0]
                        is_tmp = True

                    with Fat32Image(path) as img:
                        local_files = img.list_files(include_hidden=include_hidden)

                    with session.lock:
                        if not session.client:
                            raise NugUpdateError("Not connected to Mac")
                        remote_files = session.client.apps_manifest(include_hidden=include_hidden)
                        session.set_apps_file(path, name, is_tmp)
                        session.apps_files = local_files

                    added, updated, unchanged, removed = [], [], [], []
                    for rel, meta in sorted(local_files.items()):
                        rmeta = remote_files.get(rel)
                        if rmeta is None:
                            added.append({"rel": rel, "size": meta["size"], "crc": meta["crc"]})
                        elif rmeta["crc"] != meta["crc"] or rmeta["size"] != meta["size"]:
                            updated.append({"rel": rel, "size": meta["size"], "crc": meta["crc"]})
                        else:
                            unchanged.append({"rel": rel, "size": meta["size"], "crc": meta["crc"]})
                    for rel, rmeta in sorted(remote_files.items()):
                        if rel not in local_files:
                            removed.append({"rel": rel, "size": rmeta["size"], "crc": rmeta["crc"]})

                    self._send_json(200, {
                        "name": name,
                        "added": added,
                        "updated": updated,
                        "unchanged": unchanged,
                        "removed": removed,
                    })
                    return

                if parsed.path == "/api/apps/apply":
                    length = int(self.headers.get("Content-Length", "0"))
                    req = json.loads(self.rfile.read(length).decode("utf-8"))
                    uploads = req.get("uploads", [])
                    deletes = req.get("deletes", [])
                    total_ops = len(uploads) + len(deletes)
                    done_ops = 0
                    with session.lock:
                        if not session.client or not session.apps_path:
                            raise NugUpdateError("No Apps image loaded")
                        session.progress["apps_done"] = 0
                        session.progress["apps_total"] = max(1, total_ops)
                        with Fat32Image(session.apps_path) as img:
                            for rel in uploads:
                                meta = session.apps_files.get(rel)
                                if not meta:
                                    continue
                                session.progress["apps_msg"] = f"Uploading {rel} ({done_ops + 1}/{total_ops})..."
                                data = img.read_file(meta)
                                session.client.app_put(rel, data, mode=0o755)
                                done_ops += 1
                                session.progress["apps_done"] = done_ops
                        for rel in deletes:
                            session.progress["apps_msg"] = f"Removing {rel}..."
                            session.client.app_rm(rel)
                            done_ops += 1
                            session.progress["apps_done"] = done_ops
                        session.progress["apps_msg"] = "Refreshing NugDesk Apps menu..."
                        session.client.apps_finish()
                    self._send_json(200, {
                        "message": f"Done! Uploaded {len(uploads)} app(s), removed {len(deletes)}. NugDesk refreshed (no reboot needed)."
                    })
                    return

                self._send_json(404, {"error": "not found"})
            except Exception as exc:
                self._send_json(500, {"error": str(exc)})

    return Handler


def run_gui(web_port, open_browser=True):
    session = WebSession()

    class ThreadedHTTP(socketserver.ThreadingMixIn, http.server.HTTPServer):
        daemon_threads = True
        allow_reuse_address = True

    srv = ThreadedHTTP(("127.0.0.1", web_port), make_handler(session))
    url = f"http://127.0.0.1:{web_port}/"
    print(f"Network Update Web UI running at {url}")
    print("Press Ctrl-C to stop.")
    if open_browser:
        threading.Timer(0.3, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping.")
    finally:
        session.disconnect()
        srv.server_close()


# ---- CLI ----

def cmd_apps(args):
    img_path = args.image or DEFAULT_APPS_IMG
    with Fat32Image(img_path) as img:
        local_files = img.list_files()
        with NugUpdateClient(args.host, args.port, args.pin) as cli:
            remote_files = cli.apps_manifest(verify=args.verify)
            to_put = [
                rel for rel, meta in sorted(local_files.items())
                if rel not in remote_files
                or remote_files[rel]["crc"] != meta["crc"]
                or remote_files[rel]["size"] != meta["size"]
            ]
            to_del = [rel for rel in sorted(remote_files) if rel not in local_files] if args.delete else []
            print(f"Apps diff: {len(to_put)} to upload, {len(local_files) - len(to_put)} unchanged, {len(to_del)} to remove")
            for i, rel in enumerate(to_put, 1):
                data = img.read_file(local_files[rel])
                crc = cli.app_put(rel, data, mode=0o755)
                print(f"  [{i}/{len(to_put)}] PUT {rel} ({len(data)} B, crc {crc})")
            for rel in to_del:
                cli.app_rm(rel)
                print(f"  RM {rel}")
            cli.apps_finish()
            print("Apps updated & NugDesk refreshed.")


def cmd_os(args):
    img_path = args.image or DEFAULT_OS_IMG
    img_size, local_hashes = validate_hd00_image(img_path)
    with NugUpdateClient(args.host, args.port, args.pin) as cli:
        info = cli.os_info()
        if info["ro"]:
            raise NugUpdateError("Mac HD00 is read-only")
        if img_size > info["total_bytes"]:
            raise NugUpdateError(f"Image ({img_size} B) exceeds HD00 ({info['total_bytes']} B)")
        mac_hashes, source = cli.os_hashes(force=args.force_scan)
        changed = [
            i for i, h in enumerate(local_hashes)
            if i >= len(mac_hashes) or mac_hashes[i] != h
        ]
        xfer_b = sum(min(CHUNK_SIZE, img_size - i * CHUNK_SIZE) for i in changed)
        print(f"OS diff ({source} hashes): {len(changed)} / {len(local_hashes)} chunks changed ({xfer_b} B)")
        if not changed:
            print("OS is already up to date.")
            return
        cli.os_stage_begin(len(changed), img_size)
        with open(img_path, "rb") as fp:
            for n, idx in enumerate(changed, 1):
                fp.seek(idx * CHUNK_SIZE)
                want = min(CHUNK_SIZE, img_size - idx * CHUNK_SIZE)
                cli.os_stage_chunk(idx, fp.read(want))
                if n % 10 == 0 or n == len(changed):
                    print(f"  Staged {n}/{len(changed)} chunks...")
        cli.os_commit()
        print("OS update committed! Mac is flashing HD00 and rebooting.")


def main():
    ap = argparse.ArgumentParser(description="Host Web UI and CLI for mac68k-linux Network Update")
    sub = ap.add_subparsers(dest="cmd")

    p_gui = sub.add_parser("gui", help="Launch local Web UI")
    p_gui.add_argument("--port", type=int, default=DEFAULT_WEB_PORT)
    p_gui.add_argument("--no-browser", action="store_true")

    sub.add_parser("discover", help="Find Macs running Network Update on LAN")

    p_apps = sub.add_parser("apps", help="Diff & update apps from HD20_apps.hda")
    p_apps.add_argument("host")
    p_apps.add_argument("image", nargs="?")
    p_apps.add_argument("--port", type=int, default=DEFAULT_PORT)
    p_apps.add_argument("--pin")
    p_apps.add_argument("--verify", action="store_true")
    p_apps.add_argument("--delete", action="store_true")

    p_os = sub.add_parser("os", help="Diff, stage & flash OS from HD00_nugget_linux.hda")
    p_os.add_argument("host")
    p_os.add_argument("image", nargs="?")
    p_os.add_argument("--port", type=int, default=DEFAULT_PORT)
    p_os.add_argument("--pin")
    p_os.add_argument("--force-scan", action="store_true")

    args = ap.parse_args()
    if args.cmd in (None, "gui"):
        run_gui(getattr(args, "port", DEFAULT_WEB_PORT), not getattr(args, "no_browser", False))
    elif args.cmd == "discover":
        macs = discover_macs()
        if not macs:
            print("No Macs found.")
        for m in macs:
            print(f"{m['ip']}:{m['port']}  {m['hostname']} ({m['arch']}) pin={'yes' if m['pin_required'] else 'no'}")
    elif args.cmd == "apps":
        cmd_apps(args)
    elif args.cmd == "os":
        cmd_os(args)


if __name__ == "__main__":
    main()
