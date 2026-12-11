"""pack x64 game adapter and dependencies"""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def snapshot_apcpp(source, dll, output):
    files = subprocess.check_output(
        ["git", "-C", str(source), "ls-files", "--recurse-submodules", "-z"]
    ).decode("utf-8").split("\0")
    required = {"Archipelago.cpp", "Archipelago.h", "CMakeLists.txt", "LICENSE",
                "IXWebSocket/CMakeLists.txt", "jsoncpp/CMakeLists.txt",
                "zlib/CMakeLists.txt", "mbedtls-3.6.4.tar.bz2"}
    if not required.issubset(files):
        raise ValueError("APCpp source snapshot requires the checkout and its initialized submodules.")
    temporary = output.with_suffix(".tmp")
    try:
        with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED) as archive:
            for name in files:
                if name and name != "libAPCpp.lib":
                    archive.write(source / name, f"APCpp/{name}")
            archive.writestr("APCpp-DLL-SHA256.txt", digest(dll) + "\n")
        temporary.replace(output)
    finally:
        temporary.unlink(missing_ok=True)


def package(destination=ROOT / "dist"):
    pin = json.loads((ROOT / "client/ue4ss/dependency.json").read_text())
    apcpp_build = ROOT / "build/ue4ss/APCpp"
    apcpp_dll = apcpp_build / "Release/APCpp.dll"
    apcpp_source = apcpp_build / "Release/APCpp-source.zip"
    sources = {
        "dwmapi.dll": ROOT / "references/UE4SS/sdk-83330635/dwmapi.dll",
        "ue4ss/UE4SS.dll": ROOT / pin["runtime"],
        "ue4ss/UE4SS-settings.ini": ROOT / "client/ue4ss/UE4SS-settings.ini",
        "ue4ss/Mods/THPS12AP/dlls/main.dll": ROOT / "build/ue4ss/Release/main.dll",
        "thps12-ap-licenses/UE4SS.txt": ROOT / "references/UE4SS/current/LICENSE",
        "thps12_ap.dll": ROOT / "build/ue4ss/Release/thps12_ap.dll",
        "APCpp.dll": apcpp_dll,
        "thps12-ap-licenses/APCpp-source.zip": apcpp_source,
        "thps12-ap-launch.ps1": ROOT / "tools/launch_ap.ps1",
        "thps12-ap-licenses/mbedTLS.txt": ROOT
        / "build/ue4ss/APCpp/mbedtls-3.6.4/LICENSE",
        "thps12-ap-licenses/MinHook.txt": ROOT / "references/MinHook/LICENSE.txt",
        "thps12-ap-licenses/SOURCES.md": ROOT / "docs/SOURCES.md",
    }
    if (
        digest(sources["ue4ss/UE4SS.dll"]) != pin["runtime_sha256"]
        or digest(sources["dwmapi.dll"]) != pin["proxy_sha256"]
    ):
        raise ValueError("UE4SS runtime/proxy digest mismatch")
    for path in sources.values():
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing build/dependency/license: {path}")
    with zipfile.ZipFile(apcpp_source) as archive:
        if archive.read("APCpp-DLL-SHA256.txt").decode("ascii").strip() != digest(apcpp_dll):
            raise ValueError("APCpp.dll does not match its source archive. Rebuild before packaging.")
        apcpp_notices = {
            name: archive.read("APCpp/" + path) for name, path in {
                "APCpp": "LICENSE",
                "IXWebSocket": "IXWebSocket/LICENSE.txt",
                "JsonCpp": "jsoncpp/LICENSE",
                "zlib": "zlib/LICENSE",
            }.items()
        }
    output = destination / "ue4ss"
    output.mkdir(parents=True, exist_ok=True)
    (output / "thps12-ap-licenses/ViceCityConsole.txt").unlink(missing_ok=True)
    files = {}
    for name, source in sources.items():
        target = output / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        files[name] = digest(target)
    for name, notice in apcpp_notices.items():
        path = f"thps12-ap-licenses/{name}.txt"
        (output / path).write_bytes(notice)
        files[path] = digest(output / path)
    enabled = output / "ue4ss/Mods/THPS12AP/enabled.txt"
    enabled.write_text("", encoding="ascii")
    files[enabled.relative_to(output).as_posix()] = digest(enabled)
    launcher = output / "Launch Archipelago.cmd"
    launcher.write_text(
        '@echo off\npowershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0thps12-ap-launch.ps1"\nif errorlevel 1 pause\n',
        encoding="ascii",
    )
    files[launcher.name] = digest(launcher)
    manifest = {
        "schema": 1,
        "mode": "diagnostic",
        "files": files,
        "mission_test_gates": True,
        "exe_sha256": json.loads(
            (ROOT / "client/profiles/steam_12545762.json").read_text()
        )["exe_sha256"],
        "epic_exe_sha256": json.loads(
            (ROOT / "client/profiles/epic_1_1_3416770.json").read_text()
        )["exe_sha256"],
    }
    manifest["loader"] = "ue4ss"
    (output / "thps12-ap-install.json").write_text(
        json.dumps(manifest, indent=2), encoding="utf-8"
    )
    archive = destination / "thps12-ue4ss.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as file:
        for name in [*files, "thps12-ap-install.json"]:
            file.write(output / name, name)
    print(
        f"{archive}\nExperimental: park/mission/trick/stat guards require an isolated AP career profile"
    )
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot-apcpp", metavar=("SOURCE", "DLL", "ARCHIVE"), nargs=3, type=Path)
    parser.add_argument("--output-dir", default=ROOT / "dist", type=Path)
    args = parser.parse_args()
    if args.snapshot_apcpp:
        snapshot_apcpp(*args.snapshot_apcpp)
    else:
        package(args.output_dir)
