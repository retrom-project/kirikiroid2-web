#!/usr/bin/env python3

import argparse
import os
import zipfile
from pathlib import Path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Create a ZIP archive from a source directory."
    )
    parser.add_argument("output", type=Path, help="Output ZIP file")
    parser.add_argument("source", type=Path, help="Directory to archive")
    parser.add_argument(
        "--deflate",
        action="store_true",
        help="Compress entries with ZIP_DEFLATED instead of ZIP_STORED",
    )
    parser.add_argument(
        "--exclude",
        action="append",
        default=[],
        help="Relative POSIX path to exclude from the archive (repeatable)",
    )
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    source = args.source.resolve()
    output = args.output.resolve()
    excluded = set(args.exclude)
    compression = zipfile.ZIP_DEFLATED if args.deflate else zipfile.ZIP_STORED

    if not source.is_dir():
        raise SystemExit(f"Source directory does not exist: {source}")

    entries = sorted(
        (
            path
            for path in source.rglob("*")
            if path.is_file() and path.relative_to(source).as_posix() not in excluded
        ),
        key=lambda path: path.relative_to(source).as_posix(),
    )
    if not entries:
        raise SystemExit(f"No files found in {source}")

    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(f"{output.name}.tmp")

    try:
        kwargs = {"compresslevel": 6} if args.deflate else {}
        with zipfile.ZipFile(
            temporary, "w", compression=compression, allowZip64=True, **kwargs
        ) as archive:
            for path in entries:
                archive.write(
                    path,
                    path.relative_to(source).as_posix(),
                    compress_type=compression,
                )
        os.replace(temporary, output)
    except BaseException:
        if temporary.exists():
            temporary.unlink()
        raise


if __name__ == "__main__":
    main()
