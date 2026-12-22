#!/usr/bin/env python3
"""
nugxfer.py: Host-side Web GUI and CLI for mac68k-linux File Transfer (NUGXFER v1).

Zero external dependencies (Python 3 standard library only).

Usage:
  python3 tools/nugxfer.py                        # Launch local Web GUI
  python3 tools/nugxfer.py gui [--port 8765]      # Launch local Web GUI
  python3 tools/nugxfer.py discover               # Find Macs on LAN
  python3 tools/nugxfer.py ls <host> [path]       # List remote directory
  python3 tools/nugxfer.py get <host> <rem> [loc] # Download file or folder
  python3 tools/nugxfer.py put <host> <loc> [rem] # Upload file or folder
  python3 tools/nugxfer.py mkdir <host> <path>    # Create remote directory
  python3 tools/nugxfer.py rm <host> <path> [-r]  # Delete remote file/dir
  python3 tools/nugxfer.py mv <host> <old> <new>  # Rename/move remote path
  python3 tools/nugxfer.py df <host> [path]       # Show disk free space
  python3 tools/nugxfer.py sync <host>            # Sync Mac disks
"""
import argparse
import http.server
import io
import json
import os
import posixpath
import socket
import socketserver
import sys
import threading
import time
import urllib.parse
import webbrowser
import zipfile
import zlib

DEFAULT_PORT = 4268
CHUNK_SIZE = 4096


class NugXferError(Exception):
    pass


def discover_macs(port=DEFAULT_PORT, timeout=1.5):
    """Broadcast UDP NUGXFER? and collect replies from Macs on the LAN."""
    found = {}
    targets = ["255.255.255.255", "127.0.0.1"]
    try:
        import re, subprocess
        out = subprocess.check_output(["ifconfig"], text=True, stderr=subprocess.DEVNULL)
        for m in re.finditer(r"broadcast\s+(\d+\.\d+\.\d+\.\d+)", out):
            if m.group(1) not in targets:
                targets.insert(0, m.group(1))
        arp = subprocess.check_output(["arp", "-an"], text=True, stderr=subprocess.DEVNULL)
        for m in re.finditer(r"\((\d+\.\d+\.\d+\.\d+)\)\s+at\s+([0-9a-f:]+)", arp, re.I):
            ip, mac = m.group(1), m.group(2).lower()
            if mac in ("ff:ff:ff:ff:ff:ff", "(incomplete)"):
                continue
            if ip.startswith(("224.", "239.", "127.")) or ip.endswith(".255"):
                continue
            if ip not in targets:
                targets.append(ip)
    except Exception:
        pass
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        sock.bind(("", 0))
        sock.settimeout(0.25)
        for target in targets:
            try:
                sock.sendto(b"NUGXFER?\n", (target, port))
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
            if not line.startswith("NUGXFER! "):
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


class NugXferClient:
    """Persistent TCP client for NUGXFER v1."""

    def __init__(self, host, port=DEFAULT_PORT, pin=None, timeout=15.0):
        self.host = host
        self.port = int(port)
        self.pin = pin
        self.timeout = timeout
        self.sock = None
        self.rfile = None
        self.info = {}

    def connect(self):
        self.sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        self.sock.settimeout(self.timeout)
        self.rfile = self.sock.makefile("rb", buffering=0)
        try:
            resp = self._cmd("HELLO")
            parts = resp.split()
            if len(parts) < 6 or parts[0] != "OK" or parts[1] != "NUGXFER":
                raise NugXferError(f"Unexpected HELLO reply: {resp}")
            self.info = {
                "version": int(parts[2]),
                "arch": parts[3],
                "hostname": parts[4],
                "pin_required": parts[5] == "1",
            }
            if self.info["pin_required"]:
                if not self.pin:
                    raise NugXferError("PIN required by Mac")
                auth_resp = self._cmd(f"AUTH {self.pin}")
                if not auth_resp.startswith("OK"):
                    raise NugXferError(f"Authentication failed: {auth_resp}")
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

    def __exit__(self, exc_type, exc, tb):
        self.close()

    def _send_line(self, line):
        self.sock.sendall((line + "\n").encode("utf-8"))

    def _read_line(self):
        buf = bytearray()
        while True:
            ch = self.rfile.read(1)
            if not ch:
                raise NugXferError("Connection closed by Mac")
            if ch == b"\n":
                return buf.decode("utf-8", errors="replace").rstrip("\r")
            buf.extend(ch)
            if len(buf) > 4096:
                raise NugXferError("Response line too long")

    def _read_exact(self, n):
        chunks = bytearray()
        rem = n
        while rem > 0:
            part = self.rfile.read(min(rem, CHUNK_SIZE))
            if not part:
                raise NugXferError("Unexpected EOF during transfer")
            chunks.extend(part)
            rem -= len(part)
        return bytes(chunks)

    def _cmd(self, line):
        self._send_line(line)
        resp = self._read_line()
        if resp.startswith("ERR "):
            raise NugXferError(resp[4:])
        return resp

    def list_dir(self, path="/"):
        resp = self._cmd(f"LIST {path}")
        parts = resp.split()
        if len(parts) < 2 or parts[0] != "OK":
            raise NugXferError(f"Bad LIST response: {resp}")
        count = int(parts[1])
        entries = []
        for _ in range(count):
            line = self._read_line()
            cols = line.split("\t", 3)
            if len(cols) == 4:
                entries.append({
                    "type": cols[0],
                    "size": int(cols[1]),
                    "mode": cols[2],
                    "name": cols[3],
                })
        entries.sort(key=lambda e: (0 if e["type"] == "d" else 1, e["name"].lower()))
        return entries

    def stat(self, path):
        resp = self._cmd(f"STAT {path}")
        parts = resp.split()
        if len(parts) < 5 or parts[0] != "OK":
            raise NugXferError(f"Bad STAT response: {resp}")
        return {
            "type": parts[1],
            "size": int(parts[2]),
            "mode": parts[3],
            "mtime": int(parts[4]),
        }

    def get_stream(self, remote_path, out_fp, progress_cb=None):
        resp = self._cmd(f"GET {remote_path}")
        parts = resp.split()
        if len(parts) < 2 or parts[0] != "OK":
            raise NugXferError(f"Bad GET response: {resp}")
        total = int(parts[1])
        done = 0
        crc = 0
        while done < total:
            want = min(CHUNK_SIZE, total - done)
            chunk = self._read_exact(want)
            out_fp.write(chunk)
            crc = zlib.crc32(chunk, crc)
            done += len(chunk)
            if progress_cb:
                progress_cb(done, total)
        crc_line = self._read_line()
        if not crc_line.startswith("CRC "):
            raise NugXferError(f"Missing CRC trailer: {crc_line}")
        remote_crc = crc_line[4:].strip().lower()
        local_crc = f"{crc & 0xffffffff:08x}"
        if remote_crc != local_crc:
            raise NugXferError(f"CRC mismatch on {remote_path}: mac={remote_crc} host={local_crc}")
        return total, local_crc

    def get_bytes(self, remote_path, progress_cb=None):
        bio = io.BytesIO()
        _, crc = self.get_stream(remote_path, bio, progress_cb=progress_cb)
        return bio.getvalue(), crc

    def get_file(self, remote_path, local_path, progress_cb=None):
        os.makedirs(os.path.dirname(os.path.abspath(local_path)), exist_ok=True)
        with open(local_path, "wb") as fp:
            return self.get_stream(remote_path, fp, progress_cb=progress_cb)

    def put_stream(self, remote_path, in_fp, size, mode=0o644, progress_cb=None):
        resp = self._cmd(f"PUT {size} {mode & 0o777:o} {remote_path}")
        if resp != "READY":
            raise NugXferError(f"Expected READY, got: {resp}")
        done = 0
        crc = 0
        while done < size:
            chunk = in_fp.read(min(CHUNK_SIZE, size - done))
            if not chunk:
                raise NugXferError("Unexpected EOF reading local file")
            self.sock.sendall(chunk)
            crc = zlib.crc32(chunk, crc)
            done += len(chunk)
            if progress_cb:
                progress_cb(done, size)
        ok_line = self._read_line()
        if ok_line.startswith("ERR "):
            raise NugXferError(ok_line[4:])
        if not ok_line.startswith("OK "):
            raise NugXferError(f"Unexpected PUT reply: {ok_line}")
        remote_crc = ok_line[3:].strip().lower()
        local_crc = f"{crc & 0xffffffff:08x}"
        if remote_crc != local_crc:
            raise NugXferError(f"CRC mismatch after upload: mac={remote_crc} host={local_crc}")
        return size, local_crc

    def put_bytes(self, remote_path, data, mode=0o644, progress_cb=None):
        return self.put_stream(remote_path, io.BytesIO(data), len(data), mode=mode, progress_cb=progress_cb)

    def put_file(self, local_path, remote_path, progress_cb=None):
        st = os.stat(local_path)
        mode = st.st_mode & 0o777
        with open(local_path, "rb") as fp:
            return self.put_stream(remote_path, fp, st.st_size, mode=mode, progress_cb=progress_cb)

    def mkdir(self, path):
        self._cmd(f"MKDIR {path}")

    def mkdir_p(self, path):
        parts = [p for p in path.split("/") if p]
        cur = ""
        for p in parts:
            cur += "/" + p
            try:
                self.mkdir(cur)
            except NugXferError:
                pass

    def rm(self, path):
        self._cmd(f"RM {path}")

    def rm_tree(self, path):
        st = self.stat(path)
        if st["type"] == "d":
            for ent in self.list_dir(path):
                child = posixpath.join(path, ent["name"])
                self.rm_tree(child)
        self.rm(path)

    def mv(self, old_path, new_path):
        self._cmd(f"MV {old_path}\t{new_path}")

    def df(self, path="/"):
        resp = self._cmd(f"DF {path}")
        parts = resp.split()
        if len(parts) < 3 or parts[0] != "OK":
            raise NugXferError(f"Bad DF response: {resp}")
        return {"free_kb": int(parts[1]), "total_kb": int(parts[2])}

    def sync(self):
        self._cmd("SYNC")

    def put_tree(self, local_path, remote_path, log_fn=None):
        if os.path.isdir(local_path):
            self.mkdir_p(remote_path)
            for name in sorted(os.listdir(local_path)):
                if name in (".DS_Store",):
                    continue
                self.put_tree(
                    os.path.join(local_path, name),
                    posixpath.join(remote_path, name),
                    log_fn=log_fn,
                )
        else:
            sz, crc = self.put_file(local_path, remote_path)
            if log_fn:
                log_fn(f"PUT {remote_path} ({sz} B, crc {crc})")

    def get_tree(self, remote_path, local_path, log_fn=None):
        st = self.stat(remote_path)
        if st["type"] == "d":
            os.makedirs(local_path, exist_ok=True)
            for ent in self.list_dir(remote_path):
                self.get_tree(
                    posixpath.join(remote_path, ent["name"]),
                    os.path.join(local_path, ent["name"]),
                    log_fn=log_fn,
                )
        else:
            sz, crc = self.get_file(remote_path, local_path)
            if log_fn:
                log_fn(f"GET {remote_path} ({sz} B, crc {crc})")

    def zip_dir_bytes(self, remote_dir):
        bio = io.BytesIO()
        base = remote_dir.rstrip("/") or "/"

        def add_dir(rdir, rel):
            for ent in self.list_dir(rdir):
                rchild = posixpath.join(rdir, ent["name"])
                zchild = posixpath.join(rel, ent["name"]) if rel else ent["name"]
                if ent["type"] == "d":
                    add_dir(rchild, zchild)
                elif ent["type"] == "f":
                    data, _ = self.get_bytes(rchild)
                    zf.writestr(zchild, data)

        with zipfile.ZipFile(bio, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            add_dir(base, "")
        return bio.getvalue()


# ---- Local Web GUI Server ----

WEB_UI_HTML = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>NugXfer — Mac68k File Transfer</title>
<style>
  :root {
    --bg: #eef0f2;
    --card: #ffffff;
    --ink: #111111;
    --muted: #5a6068;
    --line: #1a1a1a;
    --soft: #d9dde2;
    --accent: #111111;
    --accent-bg: #111111;
    --accent-fg: #ffffff;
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
  .brand {
    font-weight: 800; font-size: 16px; letter-spacing: -0.02em; margin-right: 8px;
    display: flex; align-items: center; gap: 8px;
  }
  .badge {
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 11px;
    padding: 2px 6px; border: 1px solid var(--line); border-radius: 3px; background: #f5f5f5;
  }
  .conn-bar { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; flex: 1; }
  input, select, button {
    font: inherit; border: 1.5px solid var(--line); border-radius: 4px;
    padding: 5px 9px; background: #fff; color: var(--ink);
  }
  button { cursor: pointer; font-weight: 600; }
  button:hover { background: #f0f0f0; }
  button.primary { background: var(--accent-bg); color: var(--accent-fg); }
  button.primary:hover { background: #333; }
  button:disabled { opacity: 0.45; cursor: not-allowed; }
  .layout { display: flex; min-height: calc(100vh - 60px); }
  aside {
    width: 190px; background: var(--card); border-right: 1.5px solid var(--line);
    padding: 14px 12px; display: flex; flex-direction: column; gap: 6px;
  }
  aside h3 {
    margin: 6px 0 4px; font-size: 11px; text-transform: uppercase;
    letter-spacing: 0.06em; color: var(--muted);
  }
  .place-btn {
    text-align: left; border: 1px solid transparent; background: transparent;
    padding: 6px 8px; border-radius: 4px; font-weight: 500;
  }
  .place-btn:hover, .place-btn.active { background: #111; color: #fff; }
  .df-box {
    margin-top: auto; padding-top: 12px; border-top: 1px solid var(--soft);
    font-size: 12px; color: var(--muted);
  }
  .bar { height: 8px; border: 1px solid var(--line); border-radius: 2px; margin-top: 4px; background: #fff; }
  .bar > div { height: 100%; background: var(--line); width: 0%; transition: width .2s; }
  main { flex: 1; padding: 16px 20px; display: flex; flex-direction: column; gap: 12px; }
  .toolbar { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; justify-content: space-between; }
  .crumbs {
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 13px;
    display: flex; flex-wrap: wrap; gap: 4px; align-items: center;
  }
  .crumbs a { color: var(--ink); text-decoration: none; font-weight: 600; }
  .crumbs a:hover { text-decoration: underline; }
  .dropzone {
    border: 2px dashed #666; border-radius: 6px; padding: 14px; text-align: center;
    background: #fafafa; color: var(--muted); transition: all .15s;
  }
  .dropzone.over { border-color: #111; background: #e8ecf1; color: #111; }
  table {
    width: 100%; border-collapse: collapse; background: var(--card);
    border: 1.5px solid var(--line); border-radius: 4px; overflow: hidden;
  }
  th, td { padding: 8px 10px; border-bottom: 1px solid var(--soft); text-align: left; }
  th { background: #f4f5f7; font-size: 12px; text-transform: uppercase; letter-spacing: 0.04em; }
  tr:hover td { background: #f8f9fb; }
  .mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12.5px; }
  .actions { display: flex; gap: 4px; justify-content: flex-end; }
  .actions button { padding: 3px 7px; font-size: 12px; border-width: 1px; }
  .status-strip {
    background: var(--card); border: 1.5px solid var(--line); border-radius: 4px;
    padding: 8px 12px; display: flex; align-items: center; justify-content: space-between; gap: 12px;
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px;
  }
  .prog-wrap { width: 220px; }
</style>
</head>
<body>
<header>
  <div class="brand">NugXfer <span class="badge" id="macBadge">Disconnected</span></div>
  <div class="conn-bar">
    <button id="scanBtn" title="UDP broadcast discovery">Scan LAN</button>
    <select id="discovered" style="display:none"></select>
    <input id="hostInput" placeholder="Mac IP (e.g. 192.168.1.250)" size="18">
    <input id="portInput" value="4268" size="5" title="Port">
    <input id="pinInput" placeholder="PIN" size="6" maxlength="8">
    <button id="connBtn" class="primary">Connect</button>
    <button id="syncBtn" disabled>Sync Disks</button>
  </div>
</header>

<div class="layout">
  <aside>
    <h3>Places</h3>
    <button class="place-btn" data-path="/root">Home (/root)</button>
    <button class="place-btn" data-path="/apps">Apps (/apps)</button>
    <button class="place-btn" data-path="/tmp">Temp (/tmp)</button>
    <button class="place-btn" data-path="/">Root (/)</button>
    <div class="df-box">
      <div id="dfText">Disk: —</div>
      <div class="bar"><div id="dfBar"></div></div>
    </div>
  </aside>

  <main>
    <div class="toolbar">
      <div class="crumbs" id="crumbs">/</div>
      <div style="display:flex;gap:6px;flex-wrap:wrap">
        <button id="upBtn" disabled>Up</button>
        <button id="refreshBtn" disabled>Refresh</button>
        <button id="mkdirBtn" disabled>New Folder</button>
        <button id="uploadBtn" class="primary" disabled>Upload Files</button>
        <input type="file" id="filePicker" multiple style="display:none">
      </div>
    </div>

    <div class="dropzone" id="dropzone">
      Drag &amp; drop files or folders here to upload to <strong id="dropTarget">/root</strong>
    </div>

    <table>
      <thead>
        <tr><th>Name</th><th style="width:100px">Size</th><th style="width:70px">Mode</th><th style="width:210px;text-align:right">Actions</th></tr>
      </thead>
      <tbody id="fileRows">
        <tr><td colspan="4" style="color:#666;text-align:center;padding:24px">Connect to your Mac68k to browse and transfer files.</td></tr>
      </tbody>
    </table>

    <div class="status-strip">
      <div id="statusText">Ready. Start File Transfer (or /bin/nugxfer) on your Mac, then click Scan LAN or Connect.</div>
      <div class="prog-wrap"><div class="bar"><div id="progBar"></div></div></div>
    </div>
  </main>
</div>

<script>
const state = { connected: false, path: "/root", entries: [] };
const $ = id => document.getElementById(id);

function setStatus(msg, pct) {
  $("statusText").textContent = msg;
  if (typeof pct === "number") $("progBar").style.width = Math.max(0, Math.min(100, pct)) + "%";
}

function fmtSize(n) {
  if (n >= 1048576) return (n / 1048576).toFixed(1) + " MB";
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
  for (const id of ["syncBtn","upBtn","refreshBtn","mkdirBtn","uploadBtn"]) $(id).disabled = !on;
  if (!on) {
    $("fileRows").innerHTML = '<tr><td colspan="4" style="color:#666;text-align:center;padding:24px">Disconnected.</td></tr>';
    $("dfText").textContent = "Disk: —";
    $("dfBar").style.width = "0%";
  }
}

async function scanLAN() {
  setStatus("Scanning LAN for mac68k-linux...");
  try {
    const res = await api("/api/discover");
    const sel = $("discovered");
    sel.innerHTML = "";
    if (!res.macs.length) {
      sel.style.display = "none";
      setStatus("No Macs found on LAN. Enter IP manually or check File Transfer is running.");
      return;
    }
    for (const m of res.macs) {
      const opt = document.createElement("option");
      opt.value = JSON.stringify(m);
      opt.textContent = `${m.hostname} (${m.ip}:${m.port}${m.pin_required ? ", PIN" : ""})`;
      sel.appendChild(opt);
    }
    sel.style.display = "";
    const first = res.macs[0];
    $("hostInput").value = first.ip;
    $("portInput").value = first.port;
    setStatus(`Found ${res.macs.length} Mac(s) on LAN.`);
  } catch (e) {
    setStatus("Scan error: " + e.message);
  }
}

$("discovered").addEventListener("change", e => {
  const m = JSON.parse(e.target.value);
  $("hostInput").value = m.ip;
  $("portInput").value = m.port;
});

async function toggleConnect() {
  if (state.connected) {
    await api("/api/disconnect", { method: "POST" });
    setConnectedUI(false);
    setStatus("Disconnected.");
    return;
  }
  const host = $("hostInput").value.trim();
  const port = parseInt($("portInput").value, 10) || 4268;
  const pin = $("pinInput").value.trim();
  if (!host) { setStatus("Enter a Mac IP address first."); return; }
  setStatus(`Connecting to ${host}:${port}...`);
  try {
    const res = await api("/api/connect", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ host, port, pin })
    });
    setConnectedUI(true, res.info);
    setStatus(`Connected to ${res.info.hostname} (${res.info.arch}).`);
    await loadDir("/root");
  } catch (e) {
    setStatus("Connect failed: " + e.message);
  }
}

function renderCrumbs(path) {
  const el = $("crumbs");
  el.innerHTML = "";
  const parts = path.split("/").filter(Boolean);
  let acc = "";
  const rootA = document.createElement("a");
  rootA.href = "#"; rootA.textContent = "/";
  rootA.onclick = e => { e.preventDefault(); loadDir("/"); };
  el.appendChild(rootA);
  for (const p of parts) {
    acc += "/" + p;
    const target = acc;
    el.appendChild(document.createTextNode(" / "));
    const a = document.createElement("a");
    a.href = "#"; a.textContent = p;
    a.onclick = e => { e.preventDefault(); loadDir(target); };
    el.appendChild(a);
  }
  $("dropTarget").textContent = path;
  document.querySelectorAll(".place-btn").forEach(b => {
    b.classList.toggle("active", b.dataset.path === path);
  });
}

async function loadDir(path) {
  if (!state.connected) return;
  try {
    const res = await api("/api/list?path=" + encodeURIComponent(path));
    state.path = res.path;
    state.entries = res.entries;
    renderCrumbs(state.path);
    const tbody = $("fileRows");
    tbody.innerHTML = "";
    if (!res.entries.length) {
      tbody.innerHTML = '<tr><td colspan="4" style="color:#666;text-align:center;padding:20px">(empty folder)</td></tr>';
    }
    for (const ent of res.entries) {
      const full = (state.path === "/" ? "" : state.path) + "/" + ent.name;
      const tr = document.createElement("tr");
      const icon = ent.type === "d" ? "📁 " : (ent.type === "l" ? "🔗 " : "📄 ");
      const nameTd = document.createElement("td");
      if (ent.type === "d") {
        const a = document.createElement("a");
        a.href = "#"; a.textContent = icon + ent.name; a.style.fontWeight = "600"; a.style.color = "inherit";
        a.onclick = e => { e.preventDefault(); loadDir(full); };
        nameTd.appendChild(a);
      } else {
        nameTd.textContent = icon + ent.name;
      }
      const sizeTd = document.createElement("td");
      sizeTd.className = "mono";
      sizeTd.textContent = ent.type === "d" ? "—" : fmtSize(ent.size);
      const modeTd = document.createElement("td");
      modeTd.className = "mono";
      modeTd.textContent = ent.mode;
      const actTd = document.createElement("td");
      actTd.className = "actions";

      const dlBtn = document.createElement("button");
      dlBtn.textContent = ent.type === "d" ? "Zip" : "Download";
      dlBtn.onclick = () => {
        const ep = ent.type === "d" ? "/api/download-zip" : "/api/download";
        window.location.href = ep + "?path=" + encodeURIComponent(full);
      };
      const renBtn = document.createElement("button");
      renBtn.textContent = "Rename";
      renBtn.onclick = async () => {
        const nn = prompt("Rename to:", ent.name);
        if (!nn || nn === ent.name) return;
        const dst = (state.path === "/" ? "" : state.path) + "/" + nn;
        try {
          await api("/api/mv", { method: "POST", headers: {"Content-Type":"application/json"}, body: JSON.stringify({ old: full, new: dst }) });
          await loadDir(state.path);
        } catch (e) { setStatus("Rename failed: " + e.message); }
      };
      const delBtn = document.createElement("button");
      delBtn.textContent = "Delete";
      delBtn.onclick = async () => {
        if (!confirm(`Delete ${full}?`)) return;
        try {
          await api("/api/rm", { method: "POST", headers: {"Content-Type":"application/json"}, body: JSON.stringify({ path: full, recursive: ent.type === "d" }) });
          setStatus("Deleted " + full);
          await loadDir(state.path);
        } catch (e) { setStatus("Delete failed: " + e.message); }
      };
      actTd.append(dlBtn, renBtn, delBtn);
      tr.append(nameTd, sizeTd, modeTd, actTd);
      tbody.appendChild(tr);
    }
    if (res.df && res.df.total_kb > 0) {
      const used = res.df.total_kb - res.df.free_kb;
      const pct = Math.round((used / res.df.total_kb) * 100);
      $("dfText").textContent = `Free: ${(res.df.free_kb / 1024).toFixed(1)} MB / ${(res.df.total_kb / 1024).toFixed(1)} MB`;
      $("dfBar").style.width = pct + "%";
    }
  } catch (e) {
    setStatus("List failed: " + e.message);
  }
}

async function uploadFileList(items) {
  if (!state.connected || !items.length) return;
  let i = 0;
  for (const item of items) {
    i++;
    const rel = item.relPath || item.file.name;
    const dst = (state.path === "/" ? "" : state.path) + "/" + rel.replace(/^\/+/, "");
    const t0 = performance.now();
    setStatus(`Uploading (${i}/${items.length}) ${rel}...`, Math.round(((i - 1) / items.length) * 100));
    try {
      const res = await api("/api/upload?path=" + encodeURIComponent(dst), {
        method: "POST",
        body: item.file
      });
      const dt = Math.max(0.01, (performance.now() - t0) / 1000);
      const kbps = (item.file.size / 1024 / dt).toFixed(1);
      setStatus(`Uploaded ${rel} (${fmtSize(item.file.size)}, ${kbps} KB/s, CRC ${res.crc})`, Math.round((i / items.length) * 100));
    } catch (e) {
      setStatus(`Upload failed on ${rel}: ` + e.message, 0);
      return;
    }
  }
  await loadDir(state.path);
}

async function collectEntry(entry, prefix, out) {
  if (entry.isFile) {
    const file = await new Promise((res, rej) => entry.file(res, rej));
    out.push({ file, relPath: prefix ? prefix + "/" + file.name : file.name });
  } else if (entry.isDirectory) {
    const reader = entry.createReader();
    const children = await new Promise((res, rej) => {
      const all = [];
      function step() {
        reader.readEntries(batch => {
          if (!batch.length) res(all);
          else { all.push(...batch); step(); }
        }, rej);
      }
      step();
    });
    const sub = prefix ? prefix + "/" + entry.name : entry.name;
    for (const c of children) await collectEntry(c, sub, out);
  }
}

$("scanBtn").onclick = scanLAN;
$("connBtn").onclick = toggleConnect;
$("refreshBtn").onclick = () => loadDir(state.path);
$("upBtn").onclick = () => {
  if (state.path === "/") return;
  const idx = state.path.lastIndexOf("/");
  loadDir(idx <= 0 ? "/" : state.path.slice(0, idx));
};
$("mkdirBtn").onclick = async () => {
  const name = prompt("New folder name:");
  if (!name) return;
  const dst = (state.path === "/" ? "" : state.path) + "/" + name;
  try {
    await api("/api/mkdir", { method: "POST", headers: {"Content-Type":"application/json"}, body: JSON.stringify({ path: dst }) });
    await loadDir(state.path);
  } catch (e) { setStatus("mkdir failed: " + e.message); }
};
$("syncBtn").onclick = async () => {
  try {
    await api("/api/sync", { method: "POST" });
    setStatus("Disks synced on Mac.");
  } catch (e) { setStatus("Sync failed: " + e.message); }
};
$("uploadBtn").onclick = () => $("filePicker").click();
$("filePicker").onchange = e => {
  const items = Array.from(e.target.files).map(f => ({ file: f, relPath: f.name }));
  e.target.value = "";
  uploadFileList(items);
};
document.querySelectorAll(".place-btn").forEach(b => {
  b.onclick = () => loadDir(b.dataset.path);
});

const dz = $("dropzone");
dz.ondragover = e => { e.preventDefault(); dz.classList.add("over"); };
dz.ondragleave = () => dz.classList.remove("over");
dz.ondrop = async e => {
  e.preventDefault();
  dz.classList.remove("over");
  if (!state.connected) { setStatus("Connect to your Mac first."); return; }
  const out = [];
  if (e.dataTransfer.items) {
    for (const it of e.dataTransfer.items) {
      const entry = it.webkitGetAsEntry ? it.webkitGetAsEntry() : null;
      if (entry) await collectEntry(entry, "", out);
      else if (it.kind === "file") { const f = it.getAsFile(); if (f) out.push({ file: f, relPath: f.name }); }
    }
  } else {
    for (const f of e.dataTransfer.files) out.push({ file: f, relPath: f.name });
  }
  uploadFileList(out);
};
</script>
</body>
</html>
"""


class WebState:
    def __init__(self):
        self.lock = threading.Lock()
        self.client = None


def make_handler(web_state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _read_json(self):
            ln = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(ln) if ln > 0 else b"{}"
            return json.loads(raw.decode("utf-8"))

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)

            if u.path == "/":
                body = WEB_UI_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return

            if u.path == "/api/discover":
                self._send_json({"macs": discover_macs()})
                return

            if u.path == "/api/list":
                path = qs.get("path", ["/"])[0]
                with web_state.lock:
                    if not web_state.client:
                        self._send_json({"error": "Not connected"}, 400)
                        return
                    try:
                        entries = web_state.client.list_dir(path)
                        df_info = None
                        try:
                            df_info = web_state.client.df(path)
                        except NugXferError:
                            pass
                        self._send_json({"path": path, "entries": entries, "df": df_info})
                    except Exception as e:
                        self._send_json({"error": str(e)}, 500)
                return

            if u.path in ("/api/download", "/api/download-zip"):
                path = qs.get("path", ["/"])[0]
                with web_state.lock:
                    if not web_state.client:
                        self.send_error(400, "Not connected")
                        return
                    try:
                        if u.path == "/api/download-zip":
                            data = web_state.client.zip_dir_bytes(path)
                            fname = (posixpath.basename(path.rstrip("/")) or "mac68k") + ".zip"
                            ctype = "application/zip"
                        else:
                            data, _ = web_state.client.get_bytes(path)
                            fname = posixpath.basename(path) or "download.bin"
                            ctype = "application/octet-stream"
                        self.send_response(200)
                        self.send_header("Content-Type", ctype)
                        self.send_header("Content-Disposition", f'attachment; filename="{fname}"')
                        self.send_header("Content-Length", str(len(data)))
                        self.end_headers()
                        self.wfile.write(data)
                    except Exception as e:
                        self.send_error(500, str(e))
                return

            self.send_error(404)

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(u.query)

            if u.path == "/api/connect":
                body = self._read_json()
                with web_state.lock:
                    if web_state.client:
                        web_state.client.close()
                        web_state.client = None
                    try:
                        c = NugXferClient(
                            body["host"],
                            port=body.get("port", DEFAULT_PORT),
                            pin=body.get("pin") or None,
                        )
                        info = c.connect()
                        web_state.client = c
                        self._send_json({"ok": True, "info": info})
                    except Exception as e:
                        self._send_json({"error": str(e)}, 400)
                return

            if u.path == "/api/disconnect":
                with web_state.lock:
                    if web_state.client:
                        web_state.client.close()
                        web_state.client = None
                self._send_json({"ok": True})
                return

            if u.path == "/api/upload":
                path = qs.get("path", [""])[0]
                if not path:
                    self._send_json({"error": "Missing path"}, 400)
                    return
                ln = int(self.headers.get("Content-Length", "0"))
                data = self.rfile.read(ln) if ln > 0 else b""
                with web_state.lock:
                    if not web_state.client:
                        self._send_json({"error": "Not connected"}, 400)
                        return
                    try:
                        parent = posixpath.dirname(path)
                        if parent and parent != "/":
                            web_state.client.mkdir_p(parent)
                        sz, crc = web_state.client.put_bytes(path, data)
                        self._send_json({"ok": True, "size": sz, "crc": crc})
                    except Exception as e:
                        self._send_json({"error": str(e)}, 500)
                return

            if u.path in ("/api/mkdir", "/api/rm", "/api/mv", "/api/sync"):
                body = self._read_json() if int(self.headers.get("Content-Length", "0")) > 0 else {}
                with web_state.lock:
                    if not web_state.client:
                        self._send_json({"error": "Not connected"}, 400)
                        return
                    try:
                        if u.path == "/api/mkdir":
                            web_state.client.mkdir_p(body["path"])
                        elif u.path == "/api/rm":
                            if body.get("recursive"):
                                web_state.client.rm_tree(body["path"])
                            else:
                                web_state.client.rm(body["path"])
                        elif u.path == "/api/mv":
                            web_state.client.mv(body["old"], body["new"])
                        elif u.path == "/api/sync":
                            web_state.client.sync()
                        self._send_json({"ok": True})
                    except Exception as e:
                        self._send_json({"error": str(e)}, 500)
                return

            self.send_error(404)

    return Handler


def run_gui(port=8765, open_browser=True):
    web_state = WebState()
    socketserver.TCPServer.allow_reuse_address = True
    httpd = socketserver.TCPServer(("127.0.0.1", port), make_handler(web_state))
    actual_port = httpd.server_address[1]
    url = f"http://127.0.0.1:{actual_port}/"
    print(f"NugXfer Web UI running at {url} (Ctrl-C to quit)")
    if open_browser:
        threading.Timer(0.3, lambda: webbrowser.open(url)).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down...")
    finally:
        if web_state.client:
            web_state.client.close()
        httpd.server_close()


# ---- CLI ----

def add_conn_args(p):
    p.add_argument("host", help="Mac IP or hostname")
    p.add_argument("-p", "--port", type=int, default=DEFAULT_PORT, help="TCP port (default 4268)")
    p.add_argument("--pin", default=os.environ.get("NUGXFER_PIN"), help="4-digit PIN")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Host Web GUI & CLI for mac68k-linux File Transfer")
    sub = parser.add_subparsers(dest="cmd")

    p_gui = sub.add_parser("gui", help="Launch local Web GUI (default)")
    p_gui.add_argument("--port", type=int, default=8765, help="Local HTTP port (default 8765)")
    p_gui.add_argument("--no-browser", action="store_true", help="Do not auto-open browser")

    p_disc = sub.add_parser("discover", help="Scan LAN for mac68k-linux servers")
    p_disc.add_argument("-p", "--port", type=int, default=DEFAULT_PORT)
    p_disc.add_argument("--timeout", type=float, default=1.5)

    p_ls = sub.add_parser("ls", help="List remote directory")
    add_conn_args(p_ls)
    p_ls.add_argument("path", nargs="?", default="/root")

    p_get = sub.add_parser("get", help="Download remote file or directory")
    add_conn_args(p_get)
    p_get.add_argument("remote")
    p_get.add_argument("local", nargs="?")

    p_put = sub.add_parser("put", help="Upload local file or directory")
    add_conn_args(p_put)
    p_put.add_argument("local")
    p_put.add_argument("remote", nargs="?")

    p_mkdir = sub.add_parser("mkdir", help="Create remote directory")
    add_conn_args(p_mkdir)
    p_mkdir.add_argument("path")

    p_rm = sub.add_parser("rm", help="Remove remote file or directory")
    add_conn_args(p_rm)
    p_rm.add_argument("path")
    p_rm.add_argument("-r", "--recursive", action="store_true")

    p_mv = sub.add_parser("mv", help="Rename/move remote path")
    add_conn_args(p_mv)
    p_mv.add_argument("old")
    p_mv.add_argument("new")

    p_df = sub.add_parser("df", help="Show remote disk space")
    add_conn_args(p_df)
    p_df.add_argument("path", nargs="?", default="/root")

    p_sync = sub.add_parser("sync", help="Sync Mac disks")
    add_conn_args(p_sync)

    args = parser.parse_args(argv)
    if not args.cmd or args.cmd == "gui":
        run_gui(
            port=getattr(args, "port", 8765),
            open_browser=not getattr(args, "no_browser", False),
        )
        return 0

    if args.cmd == "discover":
        macs = discover_macs(port=args.port, timeout=args.timeout)
        if not macs:
            print("No Macs found on LAN.")
            return 1
        for m in macs:
            pin_s = "PIN required" if m["pin_required"] else "open"
            print(f"{m['ip']}:{m['port']}\t{m['hostname']}\t({m['arch']}, {pin_s})")
        return 0

    try:
        with NugXferClient(args.host, port=args.port, pin=args.pin) as c:
            if args.cmd == "ls":
                for e in c.list_dir(args.path):
                    suffix = "/" if e["type"] == "d" else ""
                    print(f"{e['type']} {e['mode']:>4} {e['size']:>9}  {e['name']}{suffix}")
            elif args.cmd == "get":
                local = args.local or posixpath.basename(args.remote.rstrip("/")) or "download"
                c.get_tree(args.remote, local, log_fn=print)
            elif args.cmd == "put":
                remote = args.remote or posixpath.join("/root", os.path.basename(args.local.rstrip("/")))
                c.put_tree(args.local, remote, log_fn=print)
            elif args.cmd == "mkdir":
                c.mkdir_p(args.path)
                print(f"Created {args.path}")
            elif args.cmd == "rm":
                if args.recursive:
                    c.rm_tree(args.path)
                else:
                    c.rm(args.path)
                print(f"Removed {args.path}")
            elif args.cmd == "mv":
                c.mv(args.old, args.new)
                print(f"Moved {args.old} -> {args.new}")
            elif args.cmd == "df":
                info = c.df(args.path)
                print(f"{args.path}: {info['free_kb']} KB free / {info['total_kb']} KB total")
            elif args.cmd == "sync":
                c.sync()
                print("Disks synced.")
    except NugXferError as e:
        print(f"nugxfer: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
