# MeatloafComm windowed rx Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `MountDxxFile()` sends a Dxx to a Meatloaf with Meatloaf's current `rx` protocol: prompt sync, a 192-byte credit window, board error lines shown, `0 OK` checked.

**Architecture:** The protocol moves into small `FLASHMEM` helpers in `Source/Teensy/MeatloafComm.ino` over `USBHostSerial`. A host harness includes the `.ino` with stubs and a fake Meatloaf console behind a fake `USBHostSerial`, so the protocol is tested without a board.

**Tech Stack:** Teensy 4.1 Arduino (Teensyduino 1.61.0), host C++17 harness, `node --test`.

**Spec:** `docs/superpowers/specs/2026-12-16-meatloafcomm-rx-window-design.md`

## Global Constraints

- Window 192 bytes; one `+` credits 64 bytes; one more `+` for a final partial chunk.
- Ack timeout 2500 ms without a `+`; echo wait 3000 ms; final line wait 5000 ms; wake: `\n` up to 5 times, 1500 ms each for `]# `.
- Commands end in `\n` alone. Header `"%lu %08x\n"`. Nothing sent between the last data byte and the result line.
- Every new function `FLASHMEM`; no new buffer larger than the existing 64-byte chunk; baud stays 2000000.
- Board's error line shown as received; existing messages ("Reset ML and retry", "Complete in %lu mS", mount and load prompt) unchanged.
- Target board for hardware proof: TR. Both `npm run build:tr` and `npm run build:tr-plus` must build.

## Review Focus

1. Board error before any ack (open failure, no SD): TR stops sending at the first non-`+` byte, shows the line, does not mount. — Task 1 test "open error".
2. Board stops acking mid-file: TR gives up after 2.5 s, not sooner (a 0.8 s SD write must pass). — Task 1 tests "stall" and "slow write".
3. File size a multiple of 64, not a multiple, and 0. — Task 1 tests.
4. Board checksum mismatch: its line shown, no mount. — Task 1 test.
5. A stray byte after the data (old trailing `\r\n`) reaching the shell. — Task 1 happy-path test asserts none.

---

### Task 1: Protocol in MeatloafComm.ino, proven by a host harness

**Files:**
- Modify: `Source/Teensy/MeatloafComm.ino` (whole of `MountDxxFile()` transfer section, helpers above it)
- Create: `Source/Teensy/tests/meatloaf_harness.cpp`
- Create: `Source/Teensy/tests/meatloaf-comm.test.js`

**Interfaces:**
- Produces (in `MeatloafComm.ino`, all `FLASHMEM`):
  - `bool MLWaitFor(const char *Pattern, uint32_t TimeoutmS)` — true once the bytes read end with `Pattern`.
  - `bool MLReadLine(char *Line, size_t Size, uint32_t TimeoutmS)` — skips leading `\r`/`\n`, reads to `\n`, drops `\r`, truncates to `Size-1`.
  - `bool MLWake()` — the wake sequence above.
  - `bool MLSendFile(File &DxxFile, const char *Name, uint32_t FileSize, uint32_t FileCRC32)` — sends `rx "<Name>"\n`, waits for its echo, sends the header, runs the window loop, reads the result line; shows any failure with `SendMsgPrintfln`; true only on `0 OK`.
- `HostSerialAvailabeTimeout`, `FlushUSBHostRx`, `WaitCheckresponse` stay only if still used.

- [ ] **Step 1: Baseline memory report** — before any code change, run `npm run build:tr` and `npm run build:tr-plus` (ARDUINO_CLI from the primary checkout's `tools/.cache/*/arduino-cli*`) and save both memory reports to the scratchpad.

- [ ] **Step 2: Write the harness** `meatloaf_harness.cpp`, in the style of `usb_kbd_harness.cpp`: defines `FLASHMEM`, `PSTR`, `millis()` (fake clock; an empty `available()` advances it 1 ms), `Printf_dbg` (no-op), `SendMsgPrintfln` (prints `msg <text>`), a zlib-compatible `CRC32` class, `File`/`FS` over an in-memory byte vector, and stubs for what `MountDxxFile()` reads (`IO1`, `rwRegScratch`, `rwRegCursorItemOnPg`, `SelItemFullIdx`, `MenuIdxFromRegs`, `GetCurrentFilePathName`, `MenuSource[]` with `ItemType`/`Name`, `rtD64/rtD71/rtD81`, `RegMenuTypes`, `RegMenuTypeFromFileName`, `FSfromSourceID`, `FILE_READ`, `MaxPathLength`, `USBHOST_SERIAL_8N1`); then `#include "../MeatloafComm.ino"`.
  Fake `USBHostSerial` is a Meatloaf console: echoes each command line with `\r\n`; empty line or `cd` → `]# `; `rx "<n>"` → (open-error mode: `2 Error: Can't open file!\r\n`, then count every later byte as reaching the shell) else read header line, then data, queueing one `+` per 64 bytes and one for a final partial; after the data, `0 OK\r\n]# ` or, in bad-crc mode, `2 Error: Checksum mismatch! ...\r\n]# `; `mount 8 "<n>"` → `]# `. Modes from stdin: `file <hex bytes|size N>`, `silent`, `openerror`, `stall N` (no acks after N bytes), `delay N MS` (acks for bytes after N held back MS ms), `badcrc`, `run` (calls `MountDxxFile()`).
  Output lines: `msg ...`, `cmd <line>`, `header <line>`, `data <crc32 %08x> <count>`, `maxinflight N` (bytes written minus 64 × `+` read by TR), `aftersdata N` (bytes after the data before the next command line), `shell N`, `elapsed MS`, `scratch N`.

- [ ] **Step 3: Write the tests** `meatloaf-comm.test.js`, built like `usb-kbd.test.js` (skip when no `c++` outside CI):
  - `sends a 1000-byte file and mounts it`: cmds are `""`… then `cd /sd/`, `rx "<n>"`, `mount 8 "<n>"`; `header` is `1000 ${crc32(file).toString(16).padStart(8,'0')}`; `data` crc/count match; `maxinflight` > 64 and ≤ 192; `aftersdata 0`; `scratch 1`.
  - `sends a 4096-byte file` (multiple of 64) and `an empty file`: `scratch 1`.
  - `open error`: a `msg` line contains `2 Error: Can't open file!`; no `mount` cmd; `scratch 0`; `shell` ≤ 192 + header length.
  - `stall`: `stall 640` → a `msg` contains `Ack timeout`; `elapsed` ≥ 2500 and < 3500; no mount; `scratch 0`.
  - `slow write`: `delay 16384 800` on a 20000-byte file → `scratch 1`.
  - `bad checksum`: `msg` contains `Checksum mismatch`; no mount; `scratch 0`.
  - `no prompt`: `silent` → `msg` contains `Reset ML and retry`; no `rx` cmd; `scratch 0`.

- [ ] **Step 4: Run and see them fail** — `node --test Source/Teensy/tests/meatloaf-comm.test.js`. Expected: harness builds; the window, prompt, error and stall tests fail against today's code.

- [ ] **Step 5: Implement** the helpers and rewrite the transfer in `MountDxxFile()` per the spec's Design steps 1–8. The window loop: while acks < `(FileSize+63)/64`: if `sent − acks*64 + 64 ≤ 192` and file data is left, read ≤64 bytes and `USBHostSerial.write(buf, n)`; then drain available bytes: `+` → acks++ and reset the ack timer, anything else → `MLReadLine` the rest (1000 ms) and show it, fail; ack timer > 2500 ms → "Ack timeout at %lu bytes", fail.

- [ ] **Step 6: Run the tests** — `npm test`. Expected: all pass.

- [ ] **Step 7: Commit** — `git add Source/Teensy/MeatloafComm.ino Source/Teensy/tests/meatloaf_harness.cpp Source/Teensy/tests/meatloaf-comm.test.js` and `git commit -m "firmware: MeatloafComm speaks Meatloaf's windowed rx protocol"` with a body saying why (board errors went into its shell; 1 s ack timeout under the board's 16 KB SD write; one round trip per 64 bytes).

### Task 2: Both firmware builds and memory

**Files:** none changed unless the report shows a cost to fix.

- [ ] **Step 1:** `npm run build:tr` and `npm run build:tr-plus`. Expected: both succeed.
- [ ] **Step 2:** Compare RAM1 (ITCM/DTCM, free-for-locals) and RAM2 against the Step 1 baseline. Expected: no 32 KB ITCM bank crossed and no DTCM alignment step lost; a change here means a function lost `FLASHMEM` or a string landed in DTCM — fix and amend.

### Task 3: Hardware proof (only with the go-ahead in session)

- [ ] **Step 1:** Ask: flash the main TR image from this branch to the TR the Meatloaf is plugged into, via `npm run flash`. Wait for yes.
- [ ] **Step 2:** On the C64, `<Shift-M>` a D64 and a D81: note "Complete in N mS" for each, against the same files on the image built from `main`; answer `y` and confirm the program loads.
- [ ] **Step 3:** One failure: remove the Meatloaf's SD card (or name a path it cannot write), `<Shift-M>`; expect its error line on screen, no mount, and the Meatloaf console back at `]# `.
- [ ] **Step 4:** Report board (TR), machine, PAL/NTSC, image (main), commit, and the times. Anything only eyes can settle goes back as an open question.
