"""create an MSVC import library from the official UE4SS runtime exports"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def export_names(output):
    names = re.findall(
        r"^\s*\d+\s+[0-9A-F]+\s+[0-9A-F]{8}\s+(\S+)", output, re.MULTILINE
    )
    if (
        not names
        or len(names) != len(set(names))
        or not any("CppUserModBase" in name for name in names)
    ):
        raise ValueError("Invalid UE4SS export table")
    return names


def prepare(tool_directory, destination):
    pin = json.loads((ROOT / "client/ue4ss/dependency.json").read_text())
    runtime = ROOT / pin["runtime"]
    if hashlib.sha256(runtime.read_bytes()).hexdigest() != pin["runtime_sha256"]:
        raise ValueError("UE4SS runtime differs from the pinned SDK")
    source = ROOT / "references/UE4SS/current"
    revisions = [
        (source, pin["commit"]),
        (source / "deps/first/Unreal", pin["unreal_submodule_commit"]),
    ]
    revisions.extend(
        (ROOT / "references/UE4SS" / name, revision)
        for name, revision in pin["header_dependencies"].items()
    )
    for directory, expected in revisions:
        actual = subprocess.check_output(
            ["git", "-C", str(directory), "rev-parse", "HEAD"], text=True
        ).strip()
        if actual != expected:
            raise ValueError(f"UE4SS SDK revision mismatch: {directory}")
    output = subprocess.check_output(
        [str(tool_directory / "dumpbin.exe"), "/nologo", "/exports", str(runtime)],
        text=True,
    )
    names = export_names(output)
    destination.mkdir(parents=True, exist_ok=True)
    definition = destination / "UE4SS.def"
    definition.write_text(
        'LIBRARY "UE4SS.dll"\nEXPORTS\n' + "\n".join(names) + "\n", encoding="ascii"
    )
    subprocess.run(
        [
            str(tool_directory / "lib.exe"),
            "/nologo",
            "/machine:x64",
            f"/def:{definition}",
            f"/out:{destination / 'UE4SS.lib'}",
        ],
        check=True,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool_directory", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    prepare(args.tool_directory, args.destination)
