#!/usr/bin/env python3

import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"

SOURCE_EXTENSIONS = {".cpp", ".hpp", ".h", ".c", ".S"}

SYSTEM_HEADERS = {
    "stdint.h",
    "stddef.h",
    "stdarg.h",
    "limits.h",
}

INCLUDE = re.compile(
    rb'(?m)^([ \t]*#[ \t]*include[ \t]*)'
    rb'(?:"([^"\r\n]+)"|<([^>\r\n]+)>)'
)

# All paths in this table are relative to src/.
# Each tuple contains: old directory, new directory, filenames.
GROUPS = [
    (
        "arch/x86_64", "arch/x86_64/cpu",
        """
        gdt.cpp gdt.hpp tss.cpp tss.hpp
        registers.hpp percpu.cpp percpu.hpp
        idle.cpp idle.hpp
        """
    ),
    (
        "arch/x86_64", "arch/x86_64/interrupts",
        """
        idt.cpp idt.hpp interrupt_guard.hpp interrupt_stubs.S
        interrupts.cpp interrupts.hpp apic.cpp apic.hpp
        ioapic.cpp ioapic.hpp pic.cpp pic.hpp ipi.cpp ipi.hpp
        irq_routing.cpp irq_routing.hpp
        """
    ),
    (
        "arch/x86_64", "arch/x86_64/exceptions",
        """
        exception_dump.cpp exception_dump.hpp exception_frame.hpp
        exception_info.cpp exception_info.hpp
        exceptions.cpp exceptions.hpp
        """
    ),
    (
        "arch/x86_64", "arch/x86_64/smp",
        """
        ap_trampoline.S smp.cpp smp.hpp
        panic_smp.cpp panic_smp.hpp
        """
    ),
    (
        "arch/x86_64", "arch/x86_64/paging",
        """
        paging.cpp paging.hpp tlb.cpp tlb.hpp
        """
    ),
    (
        "arch/x86_64", "arch/x86_64/time",
        "tsc.cpp tsc.hpp"
    ),
    (
        "arch/x86_64", "drivers/timers",
        "hpet.cpp hpet.hpp"
    ),
    (
        "arch/x86_64", "drivers/rtc",
        "rtc.cpp rtc.hpp"
    ),
    (
        "arch/x86_64", "drivers/serial",
        "serial.cpp serial.hpp"
    ),
    (
        "acpi", "drivers/firmware/acpi",
        "tables.cpp tables.hpp"
    ),
    (
        "graphics", "drivers/video",
        "framebuffer.cpp framebuffer.hpp"
    ),
    (
        "boot", "boot/sentinel",
        """
        boot_protocol.hpp boot_request.S
        boot_snapshot.cpp boot_snapshot.hpp
        boot_stack.cpp boot_stack.hpp
        framebuffer.cpp framebuffer.hpp
        interrupt_topology.cpp interrupt_topology.hpp
        kernel_image.cpp kernel_image.hpp
        mappings.cpp mappings.hpp
        memory_map.cpp memory_map.hpp
        modules.cpp modules.hpp
        paging_info.cpp paging_info.hpp
        reservation.cpp reservations.hpp
        """
    ),
    (
        "", "kernel/init",
        "init.cpp init.hpp"
    ),
    (
        "", "kernel/log",
        "log.cpp log.hpp"
    ),
    (
        "", "kernel/panic",
        "panic.cpp panic.hpp"
    ),
    (
        "panic", "kernel/panic",
        "mascot.cpp mascot.hpp"
    ),
    (
        "graphics", "kernel/panic",
        "panic_screen.cpp panic_screen.hpp"
    ),
    (
        "sched", "kernel/sched",
        "scheduler.cpp scheduler.hpp"
    ),
    (
        "sync", "kernel/sync",
        "output_guard.hpp spinlock.hpp"
    ),
    (
        "time", "kernel/time",
        """
        calendar.cpp calendar.hpp
        clocksource.cpp clocksource.hpp
        wallclock.cpp wallclock.hpp
        """
    ),
]


def make_move_map():
    moves = {}

    for old_dir, new_dir, names in GROUPS:
        for name in names.split():
            old = SRC / old_dir / name
            new = SRC / new_dir / name

            if old in moves:
                raise ValueError(f"duplicate source: {old}")

            if not old.is_file():
                raise ValueError(
                    f"missing source: {old.relative_to(ROOT)}"
                )

            if new.exists():
                raise ValueError(
                    f"destination already exists: {new.relative_to(ROOT)}"
                )

            for parent in new.parents:
                if parent.exists() and not parent.is_dir():
                    raise ValueError(f"not a directory: {parent}")

            moves[old] = new

    if len(set(moves.values())) != len(moves):
        raise ValueError("two sources share the same destination")

    return moves


def resolve_header(source, name, quoted):
    directories = [SRC]

    if quoted:
        directories.insert(0, source.parent)

    for directory in directories:
        candidate = (directory / name).resolve()

        if candidate.is_file():
            if not candidate.is_relative_to(SRC):
                raise ValueError(f"header outside src/: {name}")

            return candidate

    if not quoted and name in SYSTEM_HEADERS:
        return None

    raise ValueError(f"unresolved include: {name}")


def rewrite(source, original, locations):
    count = 0
    future_source = locations[source]

    def replace(match):
        nonlocal count

        quoted = match.group(2) is not None
        name = (match.group(2) or match.group(3)).decode("utf-8")

        old_header = resolve_header(source, name, quoted)

        if old_header is None:
            # Leave standard compiler headers unchanged.
            return match.group(0)

        future_header = locations[old_header]

        if future_header.parent == future_source.parent:
            target = f'"{future_header.name}"'
        else:
            relative = future_header.relative_to(SRC).as_posix()
            target = f"<{relative}>"

        result = match.group(1) + target.encode("utf-8")

        if result != match.group(0):
            count += 1

        return result

    updated = INCLUDE.sub(replace, original)
    return updated, count


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--apply",
        action="store_true",
        help="Perform relocation; otherwise preview only.",
    )
    args = parser.parse_args()

    try:
        entries = sorted(SRC.rglob("*"))

        if any(entry.is_symlink() for entry in entries):
            raise ValueError(
                "symbolic links in src/ are not supported"
            )

        files = [
            entry for entry in entries
            if entry.is_file()
        ]

        moves = make_move_map()

        locations = {
            source: moves.get(source, source)
            for source in files
        }

        if len(set(locations.values())) != len(locations):
            raise ValueError("source destination collision")

        changes = []
        total_includes = 0

        # Resolve every include against the OLD tree.
        # Prepare all rewritten files before moving anything.
        for source in files:
            if source.suffix not in SOURCE_EXTENSIONS:
                continue

            original = source.read_bytes()

            try:
                updated, count = rewrite(
                    source, original, locations
                )
            except (ValueError, KeyError, UnicodeError) as error:
                raise ValueError(
                    f"{source.relative_to(ROOT)}: {error}"
                ) from error

            if count:
                changes.append((source, updated))
                total_includes += count

    except (ValueError, OSError) as error:
        print(f"ERROR: {error}")
        print("Preflight failed. No files changed.")
        return 1

    for old, new in sorted(moves.items()):
        print(
            f"{old.relative_to(ROOT)}"
            f" -> {new.relative_to(ROOT)}"
        )

    print(f"\nFiles to move: {len(moves)}")
    print(f"Includes to rewrite: {total_includes}")
    print(f"Files with include changes: {len(changes)}")

    if not args.apply:
        print(
            "\nPreview only. Run with --apply to relocate."
        )
        return 0

    # Phase 1: move files to their planned locations.
    for old, new in moves.items():
        new.parent.mkdir(parents=True, exist_ok=True)
        old.rename(new)

    # Phase 2: install the precomputed include rewrites.
    for source, updated in changes:
        locations[source].write_bytes(updated)

    # Remove only original directories that became empty.
    old_directories = sorted(
        {
            old.parent for old in moves
            if old.parent != SRC
        },
        key=lambda path: len(path.parts),
        reverse=True,
    )

    for directory in old_directories:
        if directory.is_dir() and not any(directory.iterdir()):
            directory.rmdir()

    print("\nSource relocation complete.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())