---
name: teensyrom-bench
description: Control and test a real TeensyROM from this computer through its USB serial API (tools/bench) - which image is running, reset, launch, push and list SD files, echo serial, and on a TR+ peek, screen and typing by DMA - together with the C64 (through the commodore64-debugging skill's C64 Ultimate tooling) and a Meatloaf on the TR's USB host port (through its TCP console). Use whenever a change needs checking on hardware, the user asks to drive, test, reset or launch on the TR, to read the C64 screen, to press keys on the TR menu, or to test the Meatloaf transfer (<Shift-M>), and for any unattended TR test cycle.
---

# Driving a TeensyROM bench

Three things are on the bench, each with its own control path:

| Device | Path | Tooling |
|---|---|---|
| TeensyROM | USB serial, `$TR_PORT` or the first `/dev/cu.usbmodem*` | `tools/bench/*.py` ([README](/tools/bench/README.md)) |
| C64 (a C64 Ultimate) | Ultimate REST API | the **commodore64-debugging** skill: `screen`, `type`, `read-mem`, `write-mem`, `reset`, `screenshot` |
| Meatloaf, on the TR's USB host port | TCP console, port 23 at `$MEATLOAF_HOST` | `scripts/mlconsole.py` here |

The host names and addresses for this bench are in the commodore64-debugging skill's
"TeensyROM bench" section; never write them into a committed file (CLAUDE.md →
Hardware).

**Flashing or driving a board needs the person's go-ahead in this session** (CLAUDE.md →
Hardware). Flash with `npm run flash` (teensyrom-build skill), never a hand-rolled
loader call. Say in the report which board, machine, PAL/NTSC, image and commit a run
covered.

## The TR serial API

Run from the repo root with `python3`; standard library only.

| Need | Command | TR | TR+ |
|---|---|---|---|
| Which image answers, and its build banner | `tools/bench/probe.py` | yes | yes |
| Reset the C64 to the TR menu | `tools/bench/reset.py` | yes | yes |
| Launch a file from the SD card | `tools/bench/launch.py <path> [drive] [secs]` | yes | yes |
| Copy files to the SD card | `tools/bench/push.py <local>=<remote> ...` | yes | yes |
| List an SD folder | `tools/bench/ls.py [path] [drive]` | yes | yes |
| Echo serial output | `tools/bench/listen.py [secs] [hex]` | yes | yes |
| Peek, screen, type, keypress, colors (DMA) | `peek.py`, `screen.py`, `type.py`, `keypress.py`, `colors.py` | **no** | yes |
| Flash by SD + the C64's own updater | `tools/bench/fwupdate.py <hex>` | needs DMA for the Y/N | yes |

On a TR (Fab 0.2/0.3) there is no DMA, so the C64 side goes through the C64 Ultimate
instead: screen reads and keys from the commodore64-debugging skill. Its
`meatloaf_debug.py` needs `requests` in a venv, and `MEATLOAF_DIR` pointing at a
Meatloaf checkout (that is where it reads the C64 Ultimate's address from).

The serial port is one client at a time: nothing else (a TeensyROM app, a serial
monitor, `listen.py` in another shell) may hold it while a script or the flasher runs.

## Keys on the TR menu

The menu reads the C64's keyboard buffer, so keys injected at `$0277`/`$C6` by the
C64 Ultimate work as presses. `type` sends unshifted PETSCII; anything else goes in as
raw bytes with `write-mem 0277 <bytes>` and then `write-mem 00C6 <count>`:

| Key | PETSCII |
|---|---|
| F1 / F3 / F5 / F7 (Teensy Mem / SD / USB / Help) | `85` `86` `87` `88` |
| CRSR down / up | `11` / `91` |
| RETURN | `0D` |
| Shift-M (send the selected Dxx to Meatloaf) | `CD` |
| Y / N | `59` / `4E` |

Read the screen after each step rather than counting presses blind.

## The Meatloaf console

```bash
MEATLOAF_HOST=<host> python3 .claude/skills/teensyrom-bench/scripts/mlconsole.py 'cd /sd' 'ls cp9.d64'
```

It prints each command's output up to the next `]# ` prompt (the console's prompt is
`hh:mm:ssa meatloaf[/path]# `), with the debug log lines Meatloaf writes to the console
left in. One client at a time. Useful: `ls`, `rm`, `mount <id> <url>`, `sysinfo`,
`meminfo`. There is no checksum command, and HTTP GETs of large files stall on this
firmware, so do not read a file back over HTTP to check it.

The same console is on the USB link to the TR, at 2,000,000 baud; the TR drives it
from `MeatloafComm.ino` (`rx`, then `mount 8`). A transfer the TR reports as complete
was checked by Meatloaf against the CRC the TR sent (`0 OK`), so `ls` for the size is
the only check left.

## Recipe: the Meatloaf transfer (<Shift-M>)

1. `probe.py`: the main image, with the build you expect.
2. `push.py <local.d64>=/<name>.d64` if the image is not on the TR's SD card yet.
3. `reset.py`, then on the C64: `F3`, CRSR to the file, read the screen to confirm the
   highlight, `Shift-M` (`CD`).
4. Wait, then read the screen once: `Complete in N mS`, `Mounting as dev #8...`,
   `LOAD"*",8,1 and RUN? (y/n)`; or the error line Meatloaf sent.
5. `mlconsole.py 'ls /sd/<name>.d64'`: the size matches the local file.
6. For a failure case, make the board refuse (a name it cannot write, or no SD card in
   the Meatloaf), then try `Shift-M` again on a good file: the retry has to work.
