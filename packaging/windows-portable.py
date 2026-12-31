#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the Geeqie Inno Setup installer and portable ZIP from a native MSYS2 UCRT64 Meson build."""

import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[1]
README = """Start Geeqie from the Start menu. Settings are stored in your Windows profile.
Plugins that call external programs may require additional software.
See COPYING, share/doc/geeqie and the licenses under share and runtime/usr/share.
"""

PORTABLE_README = """Extract the whole ZIP file to a folder you can write to, such as a USB drive,
then start Geeqie.exe. Settings, collections and thumbnails are stored in the
"settings" folder beside it. To update, close Geeqie and extract the new version
over the old one; your settings are kept.
Plugins that call external programs may require additional software.
See COPYING, share/doc/geeqie and the licenses under share and runtime/usr/share.
"""
PORTABLE_MARKER = """Geeqie stores its settings in the "settings" folder while this file exists.
Without it, the settings of the Windows user profile are used.
"""


def add_tree(files, source, destination):
    if source.is_dir():
        for item in source.rglob("*"):
            if item.is_file():
                files[destination / item.relative_to(source)] = item
    elif source.is_file():
        files[destination] = source
    else:
        raise FileNotFoundError(source)


def application_files(build):
    info = build / "meson-info"
    host = json.loads((info / "intro-machines.json").read_bytes())["host"]
    if host["system"] != "windows" or host["cpu_family"] != "x86_64":
        raise ValueError("expected a native x86_64 Windows build")
    options = json.loads((info / "intro-buildoptions.json").read_bytes())
    prefix = Path(next(item["value"] for item in options if item["name"] == "prefix"))
    installed = json.loads((info / "intro-installed.json").read_bytes())
    files = {Path("COPYING"): ROOT / "COPYING"}
    for source, destination in installed.items():
        add_tree(files, Path(source), Path(destination).relative_to(prefix))
    if Path("bin/geeqie.exe") not in files:
        raise ValueError("expected bin/geeqie.exe in the Meson install plan")
    return files


def add_gtk(files, prefix):
    # GLib starts these helpers at runtime for remote commands and plugin processes.
    for helper in ("gdbus.exe", "gspawn-win64-helper.exe", "gspawn-win64-helper-console.exe"):
        add_tree(files, prefix / "bin" / helper, Path("bin") / helper)
    for directory in ("share/icons/Adwaita", "share/icons/AdwaitaLegacy",
                      "share/gtk-4.0/emoji", "etc/fonts"):
        add_tree(files, prefix / directory, Path(directory))
    for name in ("share/icons/hicolor/index.theme", "share/mime/mime.cache",
                 "share/glib-2.0/schemas/gschemas.compiled"):
        add_tree(files, prefix / name, Path(name))
    if (prefix / "share/poppler").is_dir():
        add_tree(files, prefix / "share/poppler", Path("share/poppler"))
    for domain in ("gtk40", "glib20", "gdk-pixbuf"):
        for catalog in prefix.glob(f"share/locale/*/LC_MESSAGES/{domain}.mo"):
            files[catalog.relative_to(prefix)] = catalog

    # These modules are loaded at runtime and are absent from the EXE import table.
    for directory, cache in (("lib/gdk-pixbuf-2.0/2.10.0", "loaders.cache"),
                             ("lib/gio/modules", "giomodule.cache")):
        modules = prefix / directory
        add_tree(files, modules / cache, Path(directory) / cache)
        for dll in modules.rglob("*.dll"):
            files[dll.relative_to(prefix)] = dll


def add_dependencies(files, prefix):
    system = Path(os.environ["SystemRoot"]) / "System32"
    pending = [source for source in files.values() if source.suffix.lower() in (".exe", ".dll")]
    seen = set()
    while pending:
        source = pending.pop()
        if source in seen:
            continue
        seen.add(source)
        output = subprocess.check_output([prefix / "bin/objdump.exe", "-p", source])
        for raw in re.findall(rb"DLL Name:\s*([\w.+-]+\.dll)", output, re.I):
            name = raw.decode("ascii")
            dll = prefix / "bin" / name
            if dll.is_file():
                files[Path("bin") / name] = dll
                pending.append(dll)
            elif not (name.lower().startswith(("api-ms-", "ext-ms-")) or (system / name).is_file()):
                raise FileNotFoundError(f"{source.name} requires {name}")


def add_notices(files, msys):
    """Match payload files to local pacman package versions and their notices."""
    inputs = {source.relative_to(msys).as_posix() for source in files.values()
              if source.is_relative_to(msys)}
    packages = []
    database = msys / "var/lib/pacman/local"
    if not database.is_dir():
        raise FileNotFoundError(database)
    for index in database.glob("*/files"):
        names = index.read_text(encoding="utf-8").splitlines()
        if inputs.isdisjoint(names):
            continue
        packages.append(index.parent.name)
        for name in names:
            if name.endswith("/") or "/share/licenses/" not in name:
                continue
            relative = Path(name)
            if relative.parts[0] == "ucrt64":
                files[relative.relative_to("ucrt64")] = msys / relative
            elif relative.parts[0] == "usr":
                files[Path("runtime") / relative] = msys / relative
    return "\n".join(sorted(packages)) + "\n"


def build_installer(build, files, packages):
    compiler = shutil.which("ISCC.exe")
    if not compiler:
        compiler = Path(os.environ["LOCALAPPDATA"]) / "Programs/Inno Setup 6/ISCC.exe"
        if not compiler.is_file():
            raise FileNotFoundError("Install Inno Setup 6 or add ISCC.exe to PATH")
    version = json.loads((build / "meson-info/intro-projectinfo.json").read_bytes())["version"]
    with TemporaryDirectory(dir=build) as staging:
        payload = Path(staging)
        for relative, source in files.items():
            if relative.anchor or ".." in relative.parts:
                raise ValueError(f"unsafe installation path {relative}")
            target = payload / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        (payload / "README.txt").write_text(README, encoding="utf-8")
        (payload / "packages.txt").write_text(packages, encoding="utf-8")
        subprocess.run([compiler, "/Qp", f"/O{build}", f"/DAppVersion={version}",
                        f"/DPayload={payload}", ROOT / "packaging/windows-installer.iss"], check=True)
    output = build / "geeqie-windows-x86_64-setup.exe"
    print(f"Created {output} ({output.stat().st_size / 1048576:.1f} MiB)")


def build_launcher(prefix, directory):
    """Compile Geeqie.exe, which starts bin/geeqie.exe without a console window."""
    images = []
    for size in (16, 24, 32, 48, 64, 128, 256):
        images.append((size, subprocess.check_output(
            [prefix / "bin/rsvg-convert.exe", "-w", str(size), "-h", str(size), ROOT / "data/icons/geeqie.svg"])))
    offset = 6 + 16 * len(images)
    header = struct.pack("<HHH", 0, 1, len(images))
    for size, data in images:
        header += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    (directory / "geeqie.ico").write_bytes(header + b"".join(data for _, data in images))
    (directory / "launcher.rc").write_text('1 ICON "geeqie.ico"\n', encoding="ascii")
    subprocess.run([prefix / "bin/windres.exe", "launcher.rc", "launcher.o"], cwd=directory, check=True)
    launcher = directory / "Geeqie.exe"
    subprocess.run([prefix / "bin/gcc.exe", "-O2", "-Wall", "-municode", "-mwindows", "-static", "-o", launcher,
                    ROOT / "packaging/windows-launcher.c", "launcher.o"], cwd=directory, check=True)
    return launcher


def build_portable(build, files, packages, prefix):
    output = build / "geeqie-windows-x86_64-portable.zip"
    top = Path("Geeqie-portable")
    with TemporaryDirectory(dir=build) as staging, ZipFile(output, "w", ZIP_DEFLATED, strict_timestamps=False) as archive:
        archive.write(build_launcher(prefix, Path(staging)), (top / "Geeqie.exe").as_posix())
        archive.writestr((top / "README.txt").as_posix(), PORTABLE_README)
        archive.writestr((top / "portable.txt").as_posix(), PORTABLE_MARKER)
        archive.writestr((top / "packages.txt").as_posix(), packages)
        for relative, source in sorted(files.items()):
            if relative.anchor or ".." in relative.parts:
                raise ValueError(f"unsafe path {relative}")
            archive.write(source, (top / relative).as_posix())
    print(f"Created {output} ({output.stat().st_size / 1048576:.1f} MiB)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    # Accept the previous command line for existing builds.
    parser.add_argument("--installer", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--msys", type=Path, default=Path("C:/msys64"))
    parser.add_argument("--portable", action="store_true", help="also create a portable ZIP file")
    args = parser.parse_args()
    build = args.build.resolve()
    msys = args.msys.resolve()
    prefix = msys / "ucrt64"
    subprocess.run(["ninja", "-C", build], check=True)
    files = application_files(build)
    add_gtk(files, prefix)
    add_dependencies(files, prefix)
    # The shell uses its own MSYS DLLs, isolated from the native UCRT64 DLLs.
    plugins = runpy.run_path(str(ROOT / "packaging/windows-plugins.py"))
    for source, destination in plugins["runtime_files"](msys):
        files[destination] = source
    packages = add_notices(files, msys)

    build_installer(build, files, packages)
    if args.portable:
        build_portable(build, files, packages, prefix)


if __name__ == "__main__":
    main()
