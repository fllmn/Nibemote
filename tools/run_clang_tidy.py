#!/usr/bin/env python3
"""Run the initial report-only clang-tidy pass over pure repo-owned C++ modules.

The sources below compile with tests/stubs and need no ESP-IDF compilation database.
Hub, web, hardware transport, generated sources, and third-party headers are deliberately
outside this first pass. Set CLANG_TIDY (or use --tool) to select a pinned LLVM binary.
"""

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PURE_SOURCES = (
    "components/nibe/nibe_codec.cpp",
    "components/nibe/nibe_display.cpp",
    "components/nibe/nibe_observer.cpp",
    "components/nibe/nibe_queries.cpp",
    "components/nibe/nibe_screen.cpp",
    "components/nibe/nibe_wire.cpp",
)


def build_command(tool: str) -> list[str]:
    """Build the direct-compilation command; root is the subprocess working directory."""
    return [
        tool,
        *PURE_SOURCES,
        "--",
        "-std=c++20",
        "-Wno-unused-parameter",
        "-Itests/stubs",
        "-Icomponents/nibe",
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", help="clang-tidy binary (defaults to $CLANG_TIDY or PATH)")
    parser.add_argument("--print-command", action="store_true",
                        help="print the analysis command without requiring or running clang-tidy")
    args = parser.parse_args()

    requested_tool = args.tool or os.environ.get("CLANG_TIDY", "clang-tidy")
    if args.print_command:
        print(f"cd {shlex.quote(str(ROOT))} && {shlex.join(build_command(requested_tool))}")
        return 0

    tool = shutil.which(requested_tool)
    if tool is None:
        print(
            f"clang-tidy not found: {requested_tool!r}. Install/pin LLVM clang-tidy or set "
            "CLANG_TIDY=/path/to/clang-tidy. No analysis was run.",
            file=sys.stderr,
        )
        return 127

    try:
        completed = subprocess.run(build_command(tool), cwd=ROOT, check=False)
    except OSError as error:
        print(f"could not execute clang-tidy {tool!r}: {error}", file=sys.stderr)
        return 1
    return completed.returncode


if __name__ == "__main__":
    sys.exit(main())
