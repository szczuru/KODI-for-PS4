#!/usr/bin/env python3
"""Download, verify and stage pinned Kodi Python add-on dependencies."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import zipfile

lock_path, addons_arg, cache_arg = map(Path, sys.argv[1:4])
addons = addons_arg.resolve()
cache = cache_arg.resolve()
cache.mkdir(parents=True, exist_ok=True)
for item in json.loads(lock_path.read_text(encoding="utf-8")):
    archive = cache / f"{item['id']}-{item['version']}.zip"
    if not archive.exists() or hashlib.sha256(archive.read_bytes()).hexdigest() != item["sha256"]:
        subprocess.run(["curl", "-fsSL", "--retry", "3", item["url"], "-o", str(archive)], check=True)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != item["sha256"]:
        raise SystemExit(f"SHA-256 mismatch for {item['id']}: {digest}")
    target = addons / item["id"]
    if target.exists():
        continue
    with zipfile.ZipFile(archive) as package:
        prefix = item["id"] + "/"
        for member in package.infolist():
            if not member.filename.startswith(prefix):
                raise SystemExit(f"Unexpected path in {archive.name}: {member.filename}")
            package.extract(member, addons)
    if not (target / "addon.xml").is_file():
        raise SystemExit(f"Missing addon.xml after extracting {item['id']}")
    print(f"Bundled {item['id']} {item['version']}")
