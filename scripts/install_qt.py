"""Downloads a prebuilt Qt 6 from the official online repository without the
Qt installer or an account.

    python scripts/install_qt.py --version 6.12.0 --arch win64_msvc2022_64 --out D:/Qt
        [--modules qtmultimedia,qtimageformats] [--mirror https://download.qt.io]

Result: <out>/<version>/<arch folder>/ with bin/, lib/, include/, ... ready for
CMAKE_PREFIX_PATH. Needs Python 3.9+ and the py7zr package (pip install py7zr).
"""

import argparse
import sys
import tempfile
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

try:
    import py7zr
except ImportError:  # pragma: no cover
    sys.exit("py7zr is required: pip install py7zr")


def fetch(url: str) -> bytes:
    with urllib.request.urlopen(url) as response:
        return response.read()


def download(url: str, target: Path) -> None:
    with urllib.request.urlopen(url) as response, open(target, "wb") as out:
        total = int(response.headers.get("Content-Length") or 0)
        done = 0
        while True:
            chunk = response.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if total:
                print(f"\r  {target.name}: {done * 100 // total:3d}%", end="", flush=True)
        print()


def repository_url(mirror: str, version: str, arch: str) -> str:
    compact = version.replace(".", "")
    folder = arch.replace("win64_", "")  # win64_msvc2022_64 -> msvc2022_64
    return f"{mirror}/online/qtsdkrepository/windows_x86/desktop/qt6_{compact}/qt6_{compact}_{folder}"


def packages(updates: ET.Element, wanted: list[str]) -> list[tuple[str, str, list[str]]]:
    found = []
    for package in updates.findall("PackageUpdate"):
        name = package.findtext("Name")
        if name not in wanted:
            continue
        version = package.findtext("Version") or ""
        archives = [a.strip() for a in (package.findtext("DownloadableArchives") or "").split(",") if a.strip()]
        found.append((name, version, archives))
    missing = set(wanted) - {f[0] for f in found}
    if missing:
        sys.exit(f"packages not found in the repository: {', '.join(sorted(missing))}")
    return found


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="Qt version, e.g. 6.12.0")
    parser.add_argument("--arch", default="win64_msvc2022_64")
    parser.add_argument("--out", required=True, help="installation root, e.g. D:/Qt")
    parser.add_argument("--modules", default="qtmultimedia,qtimageformats", help="comma separated add-on modules")
    parser.add_argument("--mirror", default="https://download.qt.io")
    parser.add_argument("--skip-docs", action="store_true", default=True, help="skip qtdoc archives (default)")
    args = parser.parse_args()

    compact = args.version.replace(".", "")
    base = repository_url(args.mirror, args.version, args.arch)
    print(f"repository: {base}")
    updates = ET.fromstring(fetch(f"{base}/Updates.xml"))

    wanted = [f"qt.qt6.{compact}.{args.arch}"]
    wanted += [f"qt.qt6.{compact}.addons.{m.strip()}.{args.arch}" for m in args.modules.split(",") if m.strip()]

    out = Path(args.out)
    folder = args.arch.replace("win64_", "")
    prefix = out / args.version / folder
    prefix.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="qt-download-") as temp:
        for name, version, archives in packages(updates, wanted):
            print(f"package {name} ({version})")
            for archive in archives:
                if args.skip_docs and archive.startswith("qtdoc-"):
                    continue
                url = f"{base}/{name}/{version}{archive}"
                target = Path(temp) / archive
                download(url, target)
                with py7zr.SevenZipFile(target, mode="r") as seven:
                    # older archives already carry the "<version>/<arch>/" prefix, newer ones are flat
                    names = seven.getnames()
                    nested = bool(names) and names[0].split("/")[0] == args.version
                    seven.extractall(path=out if nested else prefix)
                target.unlink()

    print(f"done: {prefix}")
    print(f"set TH_QT_DIR={prefix}")


if __name__ == "__main__":
    main()
