"""Talks to the Nexus Mods API (v3) for That Metro Exodus Mod. Settings are in dev/nexus.toml.

python dev/nexus.py info                     the mod, its version and its files (finds the ids for nexus.toml)
python dev/nexus.py pull page.bbcode         saves the mod page description to a file
python dev/nexus.py upload [notes.txt]       uploads the packed zip as a new version of the main file
python dev/nexus.py changelog notes.txt      adds changelog lines for the version in CMakeLists.txt
python dev/nexus.py page page.bbcode         replaces the mod page description

upload, changelog and page only print what they would send. Add --yes to send it.
The API key comes from the NEXUS_API_KEY environment variable.
"""

import base64
import hashlib
import json
import os
import re
import sys
import time
import tomllib
import urllib.error
import urllib.request
from pathlib import Path

API = "https://api.nexusmods.com/v3"
ROOT = Path(__file__).resolve().parent.parent
CONFIG = ROOT / "dev" / "nexus.toml"
AGENT = "mod-release-script/1.0"


def api_key():
    key = os.environ.get("NEXUS_API_KEY", "")
    if not key and sys.platform == "win32":
        # Set for the user but not seen by this shell yet, so read it where Windows keeps it.
        import winreg
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, "Environment") as env:
                key = winreg.QueryValueEx(env, "NEXUS_API_KEY")[0]
        except OSError:
            key = ""
    if not key:
        sys.exit("NEXUS_API_KEY isn't set. Get a key at https://www.nexusmods.com/settings/api-keys")
    return key


def call(method, path, body=None):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(API + path, data=data, method=method)
    req.add_header("apikey", api_key())
    req.add_header("User-Agent", AGENT)
    req.add_header("Accept", "application/json")
    if data is not None:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=60) as res:
            text = res.read().decode()
    except urllib.error.HTTPError as err:
        sys.exit(f"{method} {path} failed with {err.code}: {err.read().decode(errors='replace')[:800]}")
    return json.loads(text) if text else {}


def config():
    if not CONFIG.exists():
        sys.exit("dev/nexus.toml is missing.")
    return tomllib.loads(CONFIG.read_text(encoding="utf-8"))


def mod_version():
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    found = re.search(r"project\(ThatMetroExodusMod VERSION (\d+\.\d+\.\d+)", text)
    if not found:
        sys.exit("No version in CMakeLists.txt.")
    return found.group(1)


def need(cfg, key):
    if cfg.get(key):
        return cfg[key]
    sys.exit(f"{key} isn't in dev/nexus.toml yet. Run info first.")


def info(cfg):
    mod = call("GET", f"/games/{cfg['game']}/mods/{cfg['page']}")["data"]
    print(f"{mod['name']}  version {mod['version']}  mod_id {mod['id']}")
    main = mod.get("main_file_version") or {}
    if main:
        print(f"main file version: {json.dumps(main)[:300]}")
    files = call("GET", f"/mods/{mod['id']}/files")["data"]["mod_files"]
    for f in files:
        print(f"file {f['id']}  {f['name']}  versions {f['versions_count']}  active {f['is_active']}  last {f['last_file_uploaded_at']}")
    if not files:
        # The upload API only adds versions to a file that exists, so the first one goes up on the site.
        print("No files yet. Upload the first one on the site, then run info again for its id.")


def pull(cfg, out):
    mod = call("GET", f"/games/{cfg['game']}/mods/{cfg['page']}")["data"]
    # Nexus hands the text back with a <br /> on each line and backslashes as &#92;. Sent back like
    # that, the <br /> tags show on the page as text, so the file keeps the plain text instead.
    text = (mod.get("description") or "").replace("\n<br />", "\n").replace("&#92;", "\\")
    Path(out).write_text(text, encoding="utf-8")
    print(f"Saved the description of {mod['name']} to {out}.")


def send_zip(zip_path, raw, digest):
    started = call("POST", "/uploads", {"size_bytes": len(raw), "filename": zip_path.name, "md5": digest.hex()})["data"]
    put = urllib.request.Request(started["presigned_url"], data=raw, method="PUT")
    # The URL is signed with this type. Without it urllib sends form-urlencoded and the PUT gets a 403.
    put.add_header("Content-Type", "application/octet-stream")
    put.add_header("Content-Disposition", f'attachment; filename="{zip_path.name}"')
    put.add_header("Content-MD5", base64.b64encode(digest).decode())
    put.add_header("User-Agent", AGENT)
    with urllib.request.urlopen(put, timeout=300):
        pass
    state = call("POST", f"/uploads/{started['id']}/finalise")["data"]["state"]
    # The archive is checked after finalising, so wait for it to be ready before using it.
    for _ in range(60):
        if state == "available":
            return started["id"]
        time.sleep(2)
        state = call("GET", f"/uploads/{started['id']}")["data"]["state"]
    sys.exit(f"Upload {started['id']} is still {state}. Try the file version again later.")


def upload(cfg, notes, send):
    version = mod_version()
    zip_path = ROOT / "dist" / f"ThatMetroExodusMod-{version}.zip"
    if not zip_path.exists():
        sys.exit(f"{zip_path.name} isn't there. Run python dev/pack.py first.")
    raw = zip_path.read_bytes()
    digest = hashlib.md5(raw).digest()
    text = tidy(Path(notes).read_text(encoding="utf-8"), version) if notes else ""
    file = need(cfg, "file")
    print(f"Upload {zip_path.name} ({len(raw)} bytes, md5 {digest.hex()}) as a new version of file {file}")
    print(f"  name '{cfg['file_name']}', version {version}, old version archived: {cfg.get('archive_old', True)}")
    if text:
        print(f"  then add this changelog for {version}:\n{text}")
    if not send:
        print("Nothing sent. Add --yes to send it.")
        return

    upload_id = send_zip(zip_path, raw, digest)
    made = call("POST", f"/mod-files/{file}/versions", {
        "upload_id": upload_id,
        "name": cfg["file_name"],
        "version": version,
        "file_category": "main",
        "update_mod_version": True,
        "archive_existing_file": cfg.get("archive_old", True),
    })["data"]
    print(f"Uploaded version {version}: {json.dumps(made['version'])[:300]}")
    if text:
        add_changelog(cfg, version, text)


SECTIONS = {"new": "New", "changes": "Changed", "changed": "Changed", "fixes": "Fixed", "fixed": "Fixed"}


def tidy(text, version):
    # Nexus shows each changelog line as its own entry, with no Markdown. A heading becomes a prefix on the
    # lines under it, and the version's own title line is dropped since Nexus shows the version already.
    lines, label = [], ""
    for raw in text.splitlines():
        line = raw.strip().replace("**", "").replace("`", "")
        if not line:
            continue
        if line.startswith("#"):
            head = line.lstrip("#").strip()
            if not head.endswith(version):
                label = SECTIONS.get(head.lower(), head)
            continue
        if line.endswith(version) and len(line.split()) <= 3:
            continue
        if line[:2] in ("- ", "* "):
            line = line[2:].strip()
        lines.append(f"{label}: {line}" if label else line)
    return "\n".join(lines)


def add_changelog(cfg, version, text):
    call("POST", f"/mods/{need(cfg, 'mod_id')}/changelogs", {"version": version, "changelog": text})
    print(f"Added the changelog for {version}.")


def changelog(cfg, notes, send):
    version = mod_version()
    text = tidy(Path(notes).read_text(encoding="utf-8"), version)
    print(f"Add this changelog for {version}:\n{text}")
    if not send:
        print("Nothing sent. Add --yes to send it.")
        return
    add_changelog(cfg, version, text)


def page(cfg, source, send):
    text = Path(source).read_text(encoding="utf-8").strip()
    print(f"Replace the mod page description with {source} ({len(text)} characters).")
    if not send:
        print("Nothing sent. Add --yes to send it.")
        return
    call("PATCH", f"/mods/{need(cfg, 'mod_id')}", {"description": text})
    print("The mod page description is updated.")


def main():
    args = [a for a in sys.argv[1:] if a != "--yes"]
    send = "--yes" in sys.argv
    if not args:
        sys.exit(__doc__)
    cfg = config()
    command, rest = args[0], args[1:]
    if command == "info":
        info(cfg)
    elif command == "pull" and len(rest) == 1:
        pull(cfg, rest[0])
    elif command == "upload" and len(rest) <= 1:
        upload(cfg, rest[0] if rest else None, send)
    elif command == "changelog" and len(rest) == 1:
        changelog(cfg, rest[0], send)
    elif command == "page" and len(rest) == 1:
        page(cfg, rest[0], send)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
