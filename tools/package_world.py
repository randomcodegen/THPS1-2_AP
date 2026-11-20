"""pack apworld"""

import json
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
source = ROOT / "worlds/thps12"
output = ROOT / "dist/thps12.apworld"
manifest_path = source / "archipelago.json"
manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
manifest.update(version=7, compatible_version=7)
output.parent.mkdir(exist_ok=True)
with ZipFile(output, "w", ZIP_DEFLATED) as archive:
    for path in sorted(source.rglob("*")):
        if path != manifest_path and path.is_file() and path.suffix in {".py", ".json", ".md"}:
            archive.write(path, path.relative_to(source.parent).as_posix())
    archive.writestr("thps12/archipelago.json", json.dumps(manifest))
with ZipFile(output) as archive:
    assert archive.testzip() is None
    assert {
        "thps12/__init__.py",
        "thps12/career_catalog.json",
        "thps12/archipelago.json",
    } <= set(archive.namelist())
print(output)
