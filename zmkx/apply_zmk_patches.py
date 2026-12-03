#!/usr/bin/env python3
"""Apply zmkx/patches/*.patch to the zmk checkout, once.

Idempotent: a patch that is already in place (reverse applies cleanly) is
skipped, so running this on every configure is safe. A patch that neither
applies nor reverse-applies stops the build, because it means zmk moved and
the patch needs a rebase.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path


def git(zmk: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", str(zmk), "apply", *args], capture_output=True, text=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--zmk", required=True, help="zmk checkout root (git repo)")
    parser.add_argument("--patches", required=True, help="directory with *.patch files")
    args = parser.parse_args()

    zmk = Path(args.zmk).resolve()
    if not (zmk / "app").is_dir():
        print(f"zmkX patches: {zmk} is not a zmk checkout", file=sys.stderr)
        return 1

    for patch in sorted(Path(args.patches).resolve().glob("*.patch")):
        if git(zmk, "--reverse", "--check", str(patch)).returncode == 0:
            print(f"zmkX patches: {patch.name} already applied")
            continue
        check = git(zmk, "--check", str(patch))
        if check.returncode != 0:
            print(f"zmkX patches: {patch.name} does not apply to {zmk}:\n{check.stderr}", file=sys.stderr)
            return 1
        applied = git(zmk, str(patch))
        if applied.returncode != 0:
            print(f"zmkX patches: failed to apply {patch.name}:\n{applied.stderr}", file=sys.stderr)
            return 1
        print(f"zmkX patches: applied {patch.name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
