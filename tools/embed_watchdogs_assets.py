#!/usr/bin/env python3
"""Embed installer.png and startup.png into C++ source/header arrays."""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS = [
    ("kWatchDogsInstallerPng", os.path.join(ROOT, "app", "assets", "installer.png")),
    ("kWatchDogsStartupPng", os.path.join(ROOT, "app", "assets", "startup.png")),
]
OUT_H = os.path.join(ROOT, "app", "generated", "watchdogs_embedded_assets.h")
OUT_CPP = os.path.join(ROOT, "app", "generated", "watchdogs_embedded_assets.cpp")


def main():
    for name, path in ASSETS:
        if not os.path.isfile(path):
            sys.exit(f"Missing required asset: {path}")

    os.makedirs(os.path.dirname(OUT_H), exist_ok=True)
    with open(OUT_H, "w", encoding="utf-8", newline="\n") as hf:
        hf.write("#pragma once\n\n#include <cstddef>\n#include <cstdint>\n\nnamespace watchdogs_assets {\n\n")
        for sym, _ in ASSETS:
            hf.write(f"extern const uint8_t {sym}[];\n")
            hf.write(f"extern const size_t {sym}Size;\n")
        hf.write("\n}  // namespace watchdogs_assets\n")

    with open(OUT_CPP, "w", encoding="utf-8", newline="\n") as cf:
        cf.write('#include "watchdogs_embedded_assets.h"\n\nnamespace watchdogs_assets {\n\n')
        for sym, path in ASSETS:
            data = open(path, "rb").read()
            cf.write(f"const size_t {sym}Size = {len(data)};\n")
            cf.write(f"const uint8_t {sym}[{len(data)}] = {{\n")
            for off in range(0, len(data), 16):
                chunk = data[off : off + 16]
                cf.write("  " + ", ".join(f"0x{b:02X}" for b in chunk) + ",\n")
            cf.write("};\n\n")
        cf.write("}  // namespace watchdogs_assets\n")

    print(f"Generated {OUT_H} and {OUT_CPP}")


if __name__ == "__main__":
    main()
