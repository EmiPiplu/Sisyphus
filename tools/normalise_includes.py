#!/usr/bin/env python3

import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"

SOURCE_EXTENSIONS = {".cpp", ".hpp", ".h", ".c", ".S"}

QUOTED_INCLUDE = re.compile(
    rb'(?m)^([ \t]*#[ \t]*include[ \t]*)"([^"\r\n]+)"'
)


def find_header(source, name):
    # Match the compiler's quoted-include search order.
    for directory in (source.parent, SRC):
        candidate = (directory / name).resolve()

        if candidate.is_file():
            return candidate

    raise ValueError(f"cannot resolve include: {name}")


def rewrite(source, original):
    count = 0

    def replace(match):
        nonlocal count

        name = match.group(2).decode("utf-8")
        header = find_header(source, name)

        if not header.is_relative_to(SRC):
            raise ValueError(f"header outside src/: {name}")

        if header.parent == source.parent:
            # Headers in the same directory stay quoted.
            target = f'"{header.name}"'
        else:
            # Cross-directory headers use the source-root path.
            relative = header.relative_to(SRC).as_posix()
            target = f"<{relative}>"

        replacement = match.group(1) + target.encode("utf-8")

        if replacement != match.group(0):
            count += 1

        return replacement

    result = QUOTED_INCLUDE.sub(replace, original)
    return result, count


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--apply",
        action="store_true",
        help="Write changes; otherwise preview only.",
    )
    args = parser.parse_args()

    if not SRC.is_dir():
        parser.error(f"source directory not found: {SRC}")

    changes = []
    errors = []

    for source in sorted(SRC.rglob("*")):
        if not source.is_file():
            continue

        if source.suffix not in SOURCE_EXTENSIONS:
            continue

        original = source.read_bytes()

        try:
            updated, count = rewrite(source, original)
        except (ValueError, UnicodeError) as error:
            errors.append(f"{source.relative_to(ROOT)}: {error}")
            continue

        if count:
            changes.append((source, updated, count))

    # Validate the entire tree before modifying any files.
    if errors:
        for error in errors:
            print(f"ERROR: {error}")

        print("Aborted. No files changed.")
        return 1

    total = sum(count for _, _, count in changes)

    for source, updated, count in changes:
        print(f"{source.relative_to(ROOT)}: {count} include(s)")

        if args.apply:
            source.write_bytes(updated)

    mode = "Updated" if args.apply else "Would update"

    print(f"\n{mode} {total} includes in {len(changes)} files.")

    if not args.apply:
        print("Preview only. Run with --apply to write changes.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())