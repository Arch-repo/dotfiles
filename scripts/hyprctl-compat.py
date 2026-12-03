#!/usr/bin/env python3
"""Translate the desktop's legacy mutations to the Hyprland 0.57 Lua API.

Queries and modern Lua commands go straight to the system binary. Arguments
are serialized as Lua string literals and never interpolated into a shell.
"""
import json
import os
import shlex
import sys

REAL = "/usr/bin/hyprctl"


def translate(args):
    for index, argument in enumerate(args):
        if argument not in ("keyword", "dispatch"):
            continue
        tail = args[index + 1:]
        if not tail or (argument == "dispatch" and tail[0].startswith("hl.")):
            return args
        method = "keyword" if argument == "keyword" else "dispatch"
        value = " ".join(tail[1:])
        literal = lambda text: json.dumps(text, ensure_ascii=False)
        code = f"anto_hypr.{method}({literal(tail[0])}, {literal(value)})"
        return args[:index] + ["eval", code]
    return args


def main(args):
    if "--batch" in args:
        index = args.index("--batch")
        commands = " ".join(args[index + 1:]).split(";")
        pieces = []
        for command in commands:
            fields = shlex.split(command)
            if not fields:
                continue
            translated = translate(fields)
            if translated[0] != "eval":
                raise ValueError("Mixed Lua/legacy batch is unsupported; use separate calls")
            pieces.append(translated[1])
        args = args[:index] + ["eval", "; ".join(pieces)]
    else:
        args = translate(args)
    os.execv(REAL, [REAL, *args])


if __name__ == "__main__":
    main(sys.argv[1:])
