#!/usr/bin/env python3
"""Gets /opt/devkitpro from the official devkitpro/devkita64 image on Docker Hub, without Docker.

  dkp_image.py FOLDER     leaves the contents of /opt/devkitpro in FOLDER (which must not exist yet)

The image is pinned by its SHA-256, and so is every layer. Run it again after a cut: the download resumes.
"""
import hashlib, http.client, json, os, shutil, sys, tarfile, time, urllib.request

REPO = "devkitpro/devkita64"
DIGEST = "sha256:82575ea78651b530b2e232bb3799cfd1fe331514e053d5f724bb4b28191fb79d"   # amd64 manifest
AUTH_URL = f"https://auth.docker.io/token?service=registry.docker.io&scope=repository:{REPO}:pull"
REGISTRY = f"https://registry-1.docker.io/v2/{REPO}"
NEEDED = 3 * 10**9          # free space: ~0.7 GB of layers + ~1.1 GB unpacked, with margin
PREFIX = "opt/devkitpro"
MARK = ".nox-image"
TRIES = 5; PAUSE = 3
NET = (OSError, http.client.HTTPException, ValueError, KeyError)


class Fail(Exception):
    pass


def fetch(path, start=0):
    with urllib.request.urlopen(urllib.request.Request(AUTH_URL, headers={"User-Agent": "NoXblivion"}), timeout=30) as f:
        token = json.load(f)["token"]          # a new one each time: they expire in a few minutes
    r = urllib.request.Request(f"{REGISTRY}/{path}", headers={"User-Agent": "NoXblivion", "Accept": "application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json"})
    r.add_unredirected_header("Authorization", "Bearer " + token)     # unredirected: the token never goes to the redirect target
    if start: r.add_header("Range", f"bytes={start}-")
    return urllib.request.urlopen(r, timeout=60)


def manifest():
    for _ in range(TRIES):
        try:
            with fetch("manifests/" + DIGEST) as f: data = f.read(1 << 22)
            if "sha256:" + hashlib.sha256(data).hexdigest() != DIGEST: raise Fail("the image description does not match the expected checksum")
            return json.loads(data)["layers"]
        except NET as e:
            last = e; time.sleep(PAUSE)
    raise Fail(f"cannot reach Docker Hub ({last})")


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while d := f.read(1 << 20): h.update(d)
    return "sha256:" + h.hexdigest()


def size_of(path):
    return os.path.getsize(path) if os.path.exists(path) else 0


def download(layer, path, label):
    size, digest = layer["size"], layer["digest"]; fails = 0; shown = -1; last = "no data"
    while fails < TRIES:
        have = size_of(path)
        if have >= size:
            if have == size and sha(path) == digest: return
            os.remove(path); fails += 1; last = "checksum mismatch"
            print(f"     {label}: damaged download, starting it again", flush=True); continue
        try:
            with fetch("blobs/" + digest, have) as r:
                got = have if r.status == 206 else 0          # 200: the server ignored the range
                with open(path, "ab" if got else "wb") as o:
                    while d := r.read(1 << 18):
                        o.write(d); got += len(d)
                        p = got * 10 // size
                        if p != shown: shown = p; print(f"     {label}: {min(100, p * 10)} % of {size >> 20} MB", flush=True)
            if got < size: raise ConnectionError("the connection was cut")
        except NET as e:
            last = e
            fails = 1 if size_of(path) > have else fails + 1     # with progress, the count starts over
            print(f"     {label}: {e}; retrying", flush=True); time.sleep(PAUSE)
    raise Fail(f"could not download {label} ({last}); run this again to resume")


def parts_of(name):
    """Path components of a tar name; anything that tries to climb or is absolute stops everything."""
    p = [x for x in name.split("/") if x not in ("", ".")]
    if name.startswith("/") or ".." in p or "\0" in name: raise Fail(f"unsafe path in the image: {name!r}")
    return p


def inside(root, path):
    r = os.path.realpath(path)
    return r == root or r.startswith(root + os.sep)


def parent_of(root, rel, create):
    """Folder that holds rel, never following a link out of the tree. None if it does not exist and create is false."""
    p = root
    for c in rel[:-1]:
        p = os.path.join(p, c)
        if os.path.islink(p) and not inside(root, p): raise Fail(f"unsafe link in the image: {'/'.join(rel)}")
        if not os.path.isdir(p):
            if not create: return None
            if os.path.lexists(p): os.remove(p)
            os.mkdir(p, 0o755)
    return p


def erase(path):
    if os.path.isdir(path) and not os.path.islink(path): shutil.rmtree(path)
    elif os.path.lexists(path): os.remove(path)


def empty(folder):
    for x in os.listdir(folder): erase(os.path.join(folder, x))


def whiteouts(z, root):
    """Deletions that a layer makes on the lower ones (.wh. files)."""
    top = PREFIX.split("/")
    for e in z:
        p = parts_of(e.name)
        if not p or not p[-1].startswith(".wh."): continue
        what = p[-1][4:]; above = p[:-1]
        opaque = what == ".wh..opq"
        if not opaque and what in ("", ".", ".."): raise Fail(f"unsafe path in the image: {e.name!r}")
        gone = above if opaque else above + [what]
        if gone and gone == top[:len(gone)]: empty(root); continue          # devkitPro itself or above it
        if above[:2] != top: continue
        rel = above[2:] + [what]
        d = parent_of(root, rel, False)
        if d is None: continue
        if not inside(root, d): raise Fail(f"unsafe link in the image: {e.name!r}")
        if opaque: empty(d)
        else: erase(os.path.join(d, what))


def unpack(z, root):
    skipped = 0; top = PREFIX.split("/")
    for e in z:
        p = parts_of(e.name)
        if p[:2] != top or len(p) < 3 or p[-1].startswith(".wh."): continue
        rel = p[2:]; dst = os.path.join(parent_of(root, rel, True), rel[-1])
        if e.isdir():
            if os.path.islink(dst) or not os.path.isdir(dst): erase(dst); os.mkdir(dst, 0o755)
        elif e.isfile():
            erase(dst)
            with z.extractfile(e) as f, open(dst, "xb") as o: shutil.copyfileobj(f, o, 1 << 20)
            os.chmod(dst, (e.mode & 0o755) | 0o644)      # no setuid, nothing writable by others
            os.utime(dst, (e.mtime, e.mtime))
        elif e.issym():
            here = "/".join(rel[:-1])
            if e.linkname.startswith("/"):
                if not e.linkname.startswith("/" + PREFIX + "/"): skipped += 1; continue
                target = os.path.normpath(e.linkname[len(PREFIX) + 2:]); link = os.path.relpath(target, here or ".")
            else:
                target = os.path.normpath(os.path.join(here, e.linkname)); link = e.linkname
            if target == ".." or target.startswith("../"): skipped += 1; continue     # points outside devkitPro (pacman keyrings)
            erase(dst); os.symlink(link, dst)
        elif e.islnk():
            s = parts_of(e.linkname)
            if s[:2] != top or len(s) < 3: raise Fail(f"unsafe link in the image: {e.name!r}")
            src = os.path.join(root, *s[2:])
            if os.path.islink(src) or not os.path.isfile(src) or not inside(root, src): raise Fail(f"unsafe link in the image: {e.name!r}")
            erase(dst); os.link(src, dst)
        # devices and pipes: not needed
    return skipped


def get(dest):
    dest = os.path.abspath(dest)
    if os.path.lexists(dest):
        try:
            with open(os.path.join(dest, MARK)) as f:
                if f.read().strip() == DIGEST: print("     the image was already downloaded", flush=True); return
        except OSError: pass
        raise Fail(f"{dest} already exists; delete it or choose another folder")
    work = dest + ".part"; layers_dir = os.path.join(work, "layers"); tree = os.path.join(work, "tree")
    os.makedirs(layers_dir, exist_ok=True)
    have = sum(e.stat().st_size for e in os.scandir(layers_dir))
    shutil.rmtree(tree, ignore_errors=True)
    free = shutil.disk_usage(work).free
    if free + have < NEEDED: raise Fail(f"{NEEDED / 1e9:.0f} GB of free space are needed in {os.path.dirname(dest)} (there are {free / 1e9:.1f})")
    layers = manifest(); files = []
    for i, l in enumerate(layers, 1):
        f = os.path.join(layers_dir, l["digest"].split(":")[-1]); files.append(f)
        download(l, f, f"part {i}/{len(layers)}")
    print("     unpacking devkitPro", flush=True)
    os.mkdir(tree, 0o755); root = os.path.realpath(tree); skipped = 0
    for f in files:
        with tarfile.open(f) as z: whiteouts(z, root)
        with tarfile.open(f) as z: skipped += unpack(z, root)
    if not os.listdir(root): raise Fail("there is no devkitPro inside the image")
    if skipped: print(f"     ({skipped} link(s) pointing outside devkitPro left out)", flush=True)
    with open(os.path.join(root, MARK), "w") as f: f.write(DIGEST + "\n")
    os.rename(tree, dest)
    shutil.rmtree(work)


def main():
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"): print(__doc__); sys.exit(2)
    try: get(sys.argv[1])
    except (Fail, OSError, tarfile.TarError, EOFError) as e: print(f"ERROR: {e}", file=sys.stderr); sys.exit(1)
    except KeyboardInterrupt: print("\nCancelled; run it again to resume.", file=sys.stderr); sys.exit(130)


if __name__ == "__main__":
    main()
