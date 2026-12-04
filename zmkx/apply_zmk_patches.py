#!/usr/bin/env python3
"""Apply zmkx/patches/*.patch to the zmk checkout, once.

Patches at the top of zmkx/patches go to zmk. Patches in a subfolder go to the
checkout that the folder names: zmkx/patches/nice_oled/ goes to zmk-nice-oled
(--nice-oled). A subfolder with no checkout passed is an error.

Idempotent: a patch that is already in place (reverse applies cleanly) is
skipped, so running this on every configure is safe. A patch that neither
applies nor reverse-applies stops the build, because it means the checkout
moved and the patch needs a rebase.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path


def git(root: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", str(root), "apply", *args], capture_output=True, text=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--zmk", required=True, help="zmk checkout root (git repo)")
    parser.add_argument("--nice-oled", help="zmk-nice-oled checkout root (git repo), for patches/nice_oled/")
    parser.add_argument("--patches", required=True, help="directory with *.patch files")
    args = parser.parse_args()

    # folder name -> (checkout root, path that must exist in it, label for messages)
    targets = {"": (Path(args.zmk).resolve(), "app", "zmk")}
    if args.nice_oled:
        targets["nice_oled"] = (
            Path(args.nice_oled).resolve(),
            "boards/shields/nice_oled",
            "zmk-nice-oled",
        )

    patches_dir = Path(args.patches).resolve()
    jobs = [("", patch) for patch in sorted(patches_dir.glob("*.patch"))]
    for sub in sorted(p for p in patches_dir.iterdir() if p.is_dir()):
        if sub.name not in targets:
            print(f"zmkX patches: no checkout for patches/{sub.name}/ (add its option)", file=sys.stderr)
            return 1
        jobs += [(sub.name, patch) for patch in sorted(sub.glob("*.patch"))]

    for folder, patch in jobs:
        root, marker, label = targets[folder]
        name = f"{folder}/{patch.name}" if folder else patch.name
        if not (root / marker).is_dir():
            print(f"zmkX patches: {root} is not a {label} checkout", file=sys.stderr)
            return 1
        if git(root, "--reverse", "--check", str(patch)).returncode == 0:
            print(f"zmkX patches: {name} already applied")
            continue
        check = git(root, "--check", str(patch))
        if check.returncode != 0:
            print(f"zmkX patches: {name} does not apply to {root}:\n{check.stderr}", file=sys.stderr)
            return 1
        applied = git(root, str(patch))
        if applied.returncode != 0:
            print(f"zmkX patches: failed to apply {name}:\n{applied.stderr}", file=sys.stderr)
            return 1
        print(f"zmkX patches: applied {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
