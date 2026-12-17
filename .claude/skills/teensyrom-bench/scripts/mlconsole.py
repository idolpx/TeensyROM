#!/usr/bin/env python3
"""Run commands on a Meatloaf's TCP console and print what each one answers.

usage: mlconsole.py [--host H] [--port P] [--timeout S] '<command>' ...

The host is --host, else $MEATLOAF_HOST. The console takes one client at a time,
so a second connection waits until this one closes. Each command's output is
printed up to the next prompt (a line ending in "]# "); the prompt itself and
the echoed command are left out. Exit status is 1 if a command times out.
"""
import argparse
import os
import re
import socket
import sys
import time

PROMPT = re.compile(rb"\]# $")
ANSI = re.compile(rb"\x1b\[[0-9;]*m")


def read_to_prompt(sock, timeout):
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        sock.settimeout(max(0.05, end - time.time()))
        try:
            data = sock.recv(4096)
        except socket.timeout:
            break
        if not data:
            break
        buf += data
        if PROMPT.search(buf):
            return buf, True
    return buf, False


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("commands", nargs="+")
    ap.add_argument("--host", default=os.environ.get("MEATLOAF_HOST"))
    ap.add_argument("--port", type=int, default=23)
    ap.add_argument("--timeout", type=float, default=10, help="seconds per command")
    a = ap.parse_args()
    if not a.host:
        sys.exit("no host: pass --host or set $MEATLOAF_HOST")

    rc = 0
    with socket.create_connection((a.host, a.port), timeout=5) as sock:
        read_to_prompt(sock, 5)          # banner
        for cmd in a.commands:
            sock.sendall(cmd.encode() + b"\n")
            out, ok = read_to_prompt(sock, a.timeout)
            lines = ANSI.sub(b"", out).decode(errors="replace").replace("\r", "").split("\n")
            if lines and lines[0].strip() == cmd.strip():
                lines = lines[1:]
            if ok:
                lines = lines[:-1]       # the prompt
            else:
                lines.append(f"[no prompt after {a.timeout:g} s]")
                rc = 1
            print("\n".join(lines))
    return rc


if __name__ == "__main__":
    sys.exit(main())
