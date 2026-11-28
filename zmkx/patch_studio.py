#!/usr/bin/env python3
"""Insert the sofle subsystem into the checked-out zmk-studio-messages proto.

Field numbers 3, 4 and 5 stay as the official Studio speaks them. Field 6 is
ignored by a client that does not know it.
"""

from __future__ import annotations

import argparse
import shutil
from pathlib import Path

FIELDS = {
    "Request": "        zmk.sofle.Request sofle = 6;",
    "RequestResponse": "        zmk.sofle.Response sofle = 6;",
    "Notification": "        zmk.sofle.Notification sofle = 6;",
}


def insert_field(text: str, message: str, line: str) -> str:
    if line.strip() in text and f"message {message}" in text:
        start = text.find(f"message {message}")
        end = text.find("message ", start + 1)
        window = text[start:] if end < 0 else text[start:end]
        if "sofle = 6" in window:
            return text
    marker = f"message {message}"
    at = text.find(marker)
    if at < 0:
        raise SystemExit(f"studio.proto has no {marker}")
    oneof = text.find("oneof subsystem", at)
    if oneof < 0:
        raise SystemExit(f"{message} has no subsystem oneof")
    close = text.find("}", oneof)
    if close < 0:
        raise SystemExit(f"{message} subsystem oneof does not close")
    return text[:close] + line + "\n" + text[close:]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--messages", required=True)
    parser.add_argument("--source", required=True)
    args = parser.parse_args()
    proto_dir = Path(args.messages) / "proto" / "zmk"
    studio = proto_dir / "studio.proto"
    if not studio.is_file():
        raise SystemExit(f"missing {studio}")
    source = Path(args.source)
    shutil.copyfile(source / "sofle.proto", proto_dir / "sofle.proto")
    shutil.copyfile(source / "sofle.options", proto_dir / "sofle.options")
    text = studio.read_text()
    if 'import "sofle.proto";' not in text:
        text = text.replace('import "keymap.proto";', 'import "keymap.proto";\nimport "sofle.proto";', 1)
    for message, line in FIELDS.items():
        text = insert_field(text, message, line)
    studio.write_text(text)


if __name__ == "__main__":
    main()
