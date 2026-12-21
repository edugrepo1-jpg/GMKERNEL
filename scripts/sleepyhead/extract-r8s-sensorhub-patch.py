#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Recover the BCM4775 B1 patch from the SM-G780F Samsung kernel source."""

import argparse
import ast
import hashlib
import re
from pathlib import Path


STOCK_PATCH_SHA256 = "3b2a01e5dffdeabdc211d34cd36319d96f6d7218f21d5b2e588487c7a8e652ff"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    literals = re.findall(r'^\s*("(?:[^"\\]|\\.)*")\s*$', args.header.read_text(), re.MULTILINE)
    patch = "".join(ast.literal_eval(line) for line in literals).encode("ascii")
    if hashlib.sha256(patch).hexdigest() != STOCK_PATCH_SHA256:
        parser.error("Header does not contain the stock SM-G780F BCM4775 B1 patch")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(patch)


if __name__ == "__main__":
    main()
