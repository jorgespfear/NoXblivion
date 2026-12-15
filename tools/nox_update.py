#!/usr/bin/env python3
"""NoXblivion updater (run it with update.sh or NoXblivion-Updater.bat).

  update.sh [/path/to/default.xex] [--console IP] [--code CODE] [--check] [--force]

Downloads the newest version from GitHub, builds oblivion.nro on this PC with your own default.xex and sends it to the console,
which must be showing its "Update" screen (minus button in the settings window). Saves and settings are not touched.

  --console IP   address shown on the console        --check   only say whether there is a new version
  --code CODE    code shown on the console           --force   send it even if the console already has this version
  --work FOLDER  build folder (default: ~/noxblivion)
"""
import argparse, atexit, hashlib, hmac, json, os, re, secrets, shutil, signal, socket, subprocess, sys, threading, time, urllib.request, zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
REPO = "jorgespfear/NoXblivion"
LATEST = os.environ.get("NOX_LATEST_URL", f"https://raw.githubusercontent.com/{REPO}/main/latest.txt")
ZIP = os.environ.get("NOX_ZIP_URL", f"https://github.com/{REPO}/archive/refs/tags/v{{}}.zip")
PORT = 28770


def die(msg):
    print(f"\nERROR: {msg}", file=sys.stderr); sys.exit(1)


def parse_latest(text):
    d = dict(l.split("=", 1) for l in text.splitlines() if "=" in l)
    v = d.get("version", "").strip()
    if not re.fullmatch(r"\d+(\.\d+){1,3}", v): raise ValueError("bad version file")
    return v, d.get("en", "").strip()


def num(v): return tuple(int(x) for x in v.split("."))


def fetch(url, limit):
    r = urllib.request.Request(url, headers={"User-Agent": "NoXblivion-Updater"})
    with urllib.request.urlopen(r, timeout=30) as f: data = f.read(limit + 1)
    if len(data) > limit: raise ValueError("download too big")
    return data


def download(ver, base):
    """Source code of that version, in <base>/versions/<ver>."""
    dst = base / "versions" / ver
    if (dst / "latest.txt").is_file() and (dst / "tools/nox_update.py").is_file(): return dst
    print(f"Downloading NoXblivion {ver}...")
    tmp = base / "versions" / f"{ver}.part"; shutil.rmtree(tmp, ignore_errors=True); tmp.mkdir(parents=True)
    z = tmp / "src.zip"; z.write_bytes(fetch(ZIP.format(ver), 200 << 20))
    with zipfile.ZipFile(z) as f: f.extractall(tmp / "x")          # extractall never writes outside the folder
    dirs = [d for d in (tmp / "x").iterdir() if d.is_dir()]
    if len(dirs) != 1 or not (dirs[0] / "install.sh").is_file() or not (dirs[0] / "tools/nox_update.py").is_file(): die("the download is not a NoXblivion version with updater")
    if parse_latest((dirs[0] / "latest.txt").read_text("utf-8"))[0] != ver: die("the downloaded version is not the expected one; try again in a few minutes")
    shutil.rmtree(dst, ignore_errors=True); dirs[0].rename(dst); shutil.rmtree(tmp, ignore_errors=True)
    return dst


SCREEN = threading.Lock()      # held while a question waits for its answer: the build keeps going, but its text is printed afterwards
clean = lambda c: re.sub(r"[^A-Z0-9]", "", c.upper())


def ask_code():
    with SCREEN:
        while True:
            c = clean(input("\nCode shown on the console (8 characters), then Enter: "))
            if len(c) == 8: print("Thanks. Going on...", flush=True); return c
            print(f"That has {len(c)} characters; the code has 8 letters and numbers.")


class Build:
    """Runs install.sh --only-nro in the background; pct/ok/done can be read meanwhile."""
    def __init__(self, xex, base):
        self.pct, self.ok, self.done, self.base, self.t0 = 1, False, False, base, time.time()
        self.p = subprocess.Popen(["bash", str(HERE / "install.sh"), str(xex), "--only-nro", "--work", str(base)], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  text=True, errors="replace", start_new_session=True)
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        held = []      # never stop reading: a full pipe would stop the build
        for line in self.p.stdout:
            held.append("   " + line.rstrip())
            if SCREEN.acquire(blocking=False):
                try: print("\n".join(held), flush=True); held.clear()
                finally: SCREEN.release()
            m = re.match(r"([1-5])/5 ", line)
            if m: self.pct = max(self.pct, {1: 1, 2: 2, 3: 5, 4: 30, 5: 99}[int(m[1])])
        self.ok = self.p.wait() == 0
        if held:
            with SCREEN: print("\n".join(held), flush=True)
        self.done = True

    def stop(self):
        if self.p.poll() is None:
            try: os.killpg(self.p.pid, signal.SIGTERM)
            except OSError: pass

    def progress(self):
        if self.pct >= 30 and not self.done:     # step 4: files already compiled out of the pending ones
            w = self.base / "work/switch"
            try:
                todo = w / "todo.txt"
                if todo.stat().st_mtime >= self.t0:
                    n = [x for x in todo.read_text().split("\n") if x]; hechos = 0
                    for x in n:
                        for o in ("obj_pgo", "obj"):
                            h = w / o / (x + ".hash")
                            if h.is_file() and h.stat().st_mtime >= self.t0: hechos += 1; break
                    self.pct = max(self.pct, min(98, 30 + (65 * hechos // len(n) if n else 65)))
            except OSError: pass
        return self.pct


class Console:
    def __init__(self, ip, code, port):
        self.s = socket.create_connection((ip, port), timeout=3); self.s.settimeout(30); self.code = code.encode(); self.buf = b""
        try: self.hello()
        except BaseException: self.s.close(); raise

    def hello(self):
        m = re.fullmatch(r"NOXU1 ([0-9a-f]{32}) ([0-9.]{1,15})", self.line())
        if not m: raise ConnectionError("that address is not NoXblivion")
        self.nc, self.ver = m[1], m[2]; np = secrets.token_hex(16)
        self.put(f"AUTH {np} {self.mac('pc' + self.nc + np)}")
        a = self.line()
        if a == "NO": raise PermissionError
        if not hmac.compare_digest(a, "OK " + self.mac("consola" + self.nc + np)): raise ConnectionError("the console did not identify itself")

    def mac(self, t): return hmac.new(self.code, t.encode(), hashlib.sha256).hexdigest()
    def put(self, t): self.s.sendall(t.encode() + b"\n")

    def line(self):
        while b"\n" not in self.buf:
            d = self.s.recv(4096)
            if not d: raise ConnectionError("the console closed the connection")
            self.buf += d
            if len(self.buf) > 4096: raise ConnectionError("unexpected answer")
        l, self.buf = self.buf.split(b"\n", 1); return l.decode("ascii", "replace")

    def send(self, nro, ver):
        data = nro.read_bytes(); sha = hashlib.sha256(data).hexdigest()
        self.put(f"FILE {len(data)} {ver} {sha} {self.mac(f'file{self.nc}{len(data)}{ver}{sha}')}")
        self.s.settimeout(60); t = time.time()
        for i in range(0, len(data), 1 << 18):
            self.s.sendall(data[i:i + (1 << 18)])
            print(f"\r   sending: {min(100, (i + (1 << 18)) * 100 // len(data))} %", end="", flush=True)
        self.s.settimeout(120); a = self.line(); print(f"  ({time.time() - t:.0f} s)")
        return a


def main():
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("xex", nargs="?"); ap.add_argument("--console"); ap.add_argument("--code"); ap.add_argument("--work"); ap.add_argument("--port", type=int, default=PORT)
    for o in ("--check", "--force", "-h", "--help"): ap.add_argument(o, action="store_true")
    a = ap.parse_args()
    if a.h or a.help: print(__doc__); return
    base = Path(a.work or os.environ.get("NOX_TRABAJO") or Path.home() / "noxblivion").expanduser().resolve()
    mine = parse_latest((HERE / "latest.txt").read_text("utf-8"))[0]
    print(f"== NoXblivion updater {mine} ==")
    try: last, what = parse_latest(fetch(LATEST, 65536).decode("utf-8"))
    except Exception as e: last, what = mine, ""; print(f"Could not check for new versions ({e}); using {mine}.")
    if num(last) > num(mine): print(f"New version: {last}. {what}")
    else: print("This folder already has the newest version.")
    if a.check: return
    base.mkdir(parents=True, exist_ok=True)
    if num(last) > num(mine):
        new = download(last, base)
        sys.stdout.flush()
        os.execv(sys.executable, [sys.executable, "-I", str(new / "tools/nox_update.py"), *sys.argv[1:]])   # the new version's own updater goes on

    cfgp = base / "updater.json"
    try: cfg = json.loads(cfgp.read_text())
    except (OSError, ValueError): cfg = {}
    xex = next((p for p in (a.xex and Path(a.xex), base / "default.xex", HERE / "SD_NoXblivion/oblivion/default.xex") if p and (p / "default.xex" if p.is_dir() else p).is_file()), None)
    if a.xex and (not xex or xex != Path(a.xex)): die(f"cannot find {a.xex}")
    if not xex:
        t = input("Path to your default.xex: ").strip().strip('"')
        if re.match(r"[A-Za-z]:\\", t) and shutil.which("wslpath"): t = subprocess.run(["wslpath", "-u", t], capture_output=True, text=True).stdout.strip()
        xex = Path(t)
        if not t or not xex.exists(): die("default.xex not found")

    print("\nOn the console: open NoXblivion and press the minus button (-) in the settings window.")
    ip = a.console or cfg.get("ip", "")
    if not a.console: ip = input(f"IP address shown on the console{f' [{ip}]' if ip else ''}: ").strip() or ip
    try: socket.inet_aton(ip); assert ip.count(".") == 3
    except (OSError, AssertionError): die("that is not an IP address (example: 192.168.1.50)")
    codes = cfg.get("codes") or {cfg.get("ip", ""): cfg.get("code", "")}      # each console has its own code
    code = clean(a.code or codes.get(ip, ""))
    if len(code) != 8: code = ask_code()

    nro = base / "work/switch/oblivion.nro"; b = Build(xex, base); atexit.register(b.stop); said = 0; con = None; fails = 0; sending = False
    while True:
        if b.done and not b.ok:
            if con:
                try: con.put("MSG 0 ERROR")
                except OSError: pass
            die("the new version could not be built. If a program is missing, run the installer once (NoXblivion-Installer.bat / install.sh).")
        try:
            if not con:
                con = Console(ip, code, a.port); print(f"Connected to the console (it has {con.ver}).", flush=True)
                fd = os.open(cfgp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                with os.fdopen(fd, "w") as f: json.dump({"ip": ip, "code": code, "codes": {**codes, ip: code}}, f)
                if num(con.ver) >= num(mine) and not a.force:
                    con.put("MSG 100 UPTODATE"); print(f"The console already has version {con.ver}. Nothing to do (--force sends it anyway)."); return
            if not b.done: con.put(f"MSG {b.progress()} BUILD"); time.sleep(1); continue
            sending = True; r = con.send(nro, mine); sending = False
            if r == "DONE": print(f"\nDone: the console now has NoXblivion {mine}. Close it on the console and open it again."); return
            fails += 1
            if fails == 3: die(f"the console could not save the file ({r}). Is there free space on the SD card?")
            print(f"The console could not save it: {r}. Trying again...")
        except PermissionError:
            print("\nThe console rejected the code."); code = ask_code()
        except OSError as e:
            if time.time() - said > 30 and b.done: print(f"Waiting for the console at {ip} (is its Update screen open?)...", flush=True); said = time.time()
            if con: print(f"\nConnection lost ({e}); trying again...", flush=True)
            if sending:
                sending = False; fails += 1
                if fails == 3: die("the console stopped receiving 3 times. Look at the message on its screen (SD card full or weak Wi-Fi?).")
        if con: con.s.close(); con = None
        time.sleep(2)


if __name__ == "__main__":
    try: main()
    except (KeyboardInterrupt, EOFError): print("\nCancelled.")
