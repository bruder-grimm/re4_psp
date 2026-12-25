#!/usr/bin/env python3
"""Index files the PSP DVD API can open in an installed asset tree: a sorted line per file, path<TAB>size."""

import argparse
import re
import struct
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path)
    parser.add_argument("--rel-table", type=Path, help="generate headers for statically linked modules")
    args = parser.parse_args()
    if not args.disc.is_dir():
        parser.error("asset directory does not exist")
    if args.rel_table:
        modules = re.findall(r'^    \{(\d+), "([A-Za-z0-9_]+)",',
                             args.rel_table.read_text(), re.MULTILINE)
        if not modules:
            parser.error("no native modules in REL table")
        rel = args.disc / "rel"
        rel.mkdir(exist_ok=True)
        for module_id, name in modules:
            (rel / f"{name.lower()}.rel").write_bytes(struct.pack("<I72x", int(module_id)))
    output = args.disc / "files.idx"
    names = sorted(
        path.relative_to(args.disc).as_posix()
        for path in args.disc.rglob("*", recurse_symlinks=True)   # disc farms link folders of other trees
        if path.is_file()
        and path != output
        and not path.name.startswith(".")
        and path.suffix not in {".ge", ".pak", ".at3", ".vag"}
    )
    if not names or any(name != name.lower() or len(name) >= 255 or
                        any(ch in name for ch in (":", "\\", "..", "\n", "\t"))
                        for name in names):
        parser.error("empty asset tree or invalid asset path")
    index = "".join(f"{name}\t{(args.disc / name).stat().st_size}\n" for name in names).encode("ascii")
    if len(index) > 256 * 1024:
        parser.error("asset index is too large")
    output.write_bytes(index)


if __name__ == "__main__":
    main()
