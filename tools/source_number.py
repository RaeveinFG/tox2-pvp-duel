"""Writes a number that stands for the sources the game is built from.

Two PCs can only fight each other online with the same program, and every player builds a copy of their own. Two builds
of the same sources are never the same file (other folders, another compiler), so the PCs compare this number instead.
The build runs this script every time; the file it writes only changes when a source did.

Usage: python tools/source_number.py --out FILE [--generated FOLDER]
"""

import argparse
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FOLDERS = ("runtime/include", "runtime/src")
# Anything else in those folders (an editor's copy, a list for CMake) is not part of the program.
KINDS = frozenset((".c", ".cpp", ".h", ".inc", ".mm"))

TEXT = """// Written by tools/source_number.py at every build; do not edit.
#include "overlay/source_number.h"

namespace tox2 {{

const std::uint64_t kSourceNumber = 0x{number:016x}ull;

}}  // namespace tox2
"""


def source_files(folder: Path) -> list[tuple[str, Path]]:
    """The sources below `folder` with their names in it, in an order that is the same on every system."""
    return sorted((path.relative_to(folder).as_posix(), path)
                  for path in folder.rglob("*") if path.suffix in KINDS and path.is_file())


def source_number(folders: list[tuple[str, Path]]) -> int:
    """The number for the sources in `folders`, each given as its name and its place on this PC."""
    digest = hashlib.sha256()
    for name, folder in folders:
        files = source_files(folder)
        if not files:
            raise FileNotFoundError(f"no sources in {folder}")
        for file_name, path in files:
            # Git and editors change the line ends of a file, which changes nothing in the program.
            data = path.read_bytes().replace(b"\r", b"")
            digest.update(f"{name}/{file_name}\0{len(data)}\0".encode())
            digest.update(data)
    return int.from_bytes(digest.digest()[:8], "big")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, required=True, help="C++ file to write")
    parser.add_argument("--generated", type=Path, help="output folder of 'ps3tool emit'")
    args = parser.parse_args(argv)
    folders = [(name, ROOT / name) for name in FOLDERS]
    if args.generated:
        # Under a name of its own: where the folder is differs from player to player.
        folders.append(("generated", args.generated))
    text = TEXT.format(number=source_number(folders))
    # An unchanged file keeps its time, so nothing is compiled or linked again because of it.
    if not args.out.exists() or args.out.read_text(encoding="utf-8") != text:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
