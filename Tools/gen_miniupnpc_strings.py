#!/usr/bin/env python3
"""Generate MiniUPnPc's MSVC headers without Windows Script Host or WMI."""

import argparse
from pathlib import Path
import re
import sys


def generate(source, output, os_version):
    version = (source / "VERSION").read_text(encoding="ascii").splitlines()[0]
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError("Expected a three-component MiniUPnPc VERSION")
    if not re.fullmatch(r"\d+\.\d+\.\d+", os_version):
        raise ValueError("Expected a three-component Windows version")
    lines = (source / "miniupnpcstrings.h.in").read_text(encoding="ascii").splitlines()
    replacements = {
        "OS_STRING": '"MSWindows/' + os_version + '"',
        "MINIUPNPC_VERSION_STRING": '"' + version + '"',
    }
    for index, line in enumerate(lines):
        fields = line.split(" ")
        if len(fields) >= 3 and fields[0] == "#define" and fields[1] in replacements:
            lines[index] = "#define " + fields[1] + " " + replacements[fields[1]]
    major, minor, micro = version.split(".")
    resource = [
        '#define LIBMINIUPNPC_DOTTED_VERSION "' + version + '"',
        "#define LIBMINIUPNPC_MAJOR_VERSION " + major,
        "#define LIBMINIUPNPC_MINOR_VERSION " + minor,
        "#define LIBMINIUPNPC_MICRO_VERSION " + micro,
    ]
    output.mkdir(parents=True, exist_ok=True)
    for name, content in (("miniupnpcstrings.h", lines), ("rc_version.h", resource)):
        data = ("\r\n".join(content) + "\r\n").encode("ascii")
        target = output / name
        if not target.exists() or target.read_bytes() != data:
            target.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--os-version", help="Override for reproducible verification")
    args = parser.parse_args()
    os_version = args.os_version
    if os_version is None:
        version = sys.getwindowsversion().platform_version
        os_version = ".".join(map(str, version))
    generate(args.source, args.output, os_version)


if __name__ == "__main__":
    main()
