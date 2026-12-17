# MeatloafComm: speak Meatloaf's current `rx` protocol

## Intent

`<Shift-M>` in the TR menu sends the highlighted D64/D71/D81 to a Meatloaf on
the USB host port, mounts it as device 8 and offers to run it
(`MountDxxFile()` in `Source/Teensy/MeatloafComm.ino`). Meatloaf's console
`rx` command changed (Meatloaf `lib/console/Commands/XFERCommands.cpp`,
commit 26cf75d0; its host-side reference is Meatloaf's `serial_xfer.py`).
The TR side should speak that protocol as the reference does, so transfers
are correct and fast.

## Goals

- Sync on the console prompt (`]# `) instead of the `Z` echo.
- Keep up to 192 bytes in flight, counting each `+` as a credit for 64 bytes,
  as `put_segment` in `serial_xfer.py` does.
- Stop at the first byte that is not `+` and show the board's
  `<n> Error: ...` line on the C64 screen; never keep streaming file data
  into Meatloaf's shell.
- Wait for each ack longer than the board's own 2 s receive timeout, so a
  16 KB SD write (0.8 s seen) cannot trip it.
- End on the board's `0 OK` line; show its error line otherwise.

## Non-goals

- Segments with offsets, per-segment CRC and retries (the script's answer to
  a CH340 on macOS dropping bytes). Nobody has seen a drop on the TR link;
  added only once one is (CLAUDE.md, Findings rule 3).
- `tx` (Meatloaf to TR), other entry paths, settings or menu changes.

## Constraints

- Thread-mode code: everything stays `FLASHMEM`; no new RAM buffers beyond
  the existing 64-byte stack chunk; strings stay as they are today.
- The main loop blocks during the transfer, as it does today.
- Both `npm run build:tr` and `npm run build:tr-plus` build; compare memory
  reports before and after.

## Approaches

- **A. Correct the stop-and-wait flow:** prompt sync, error detection,
  longer timeout, `0 OK` check. One round trip per 64 bytes over USB.
- **B. A plus a 192-byte send window** (chosen). Most of the script's speed,
  no new buffer. 192 stays under the board's RX ring with or without PSRAM
  (4096 / 256).
- **C. B plus 32 KB segments and retries.** Full port; doubles the code and
  guards a failure not seen on this link.

## Design

1. `USBHostSerial.begin(2000000)`, flush.
2. Wake: send `\n` up to 5 times, each time waiting up to 1.5 s for `]# `.
   No prompt: "Reset ML and retry", as today.
3. `cd /sd/\n`, wait for the prompt.
4. CRC32 of the file, as today.
5. Send `rx "<name>"\n` and wait up to 3 s for its echo. Send
   `<size> <crc %08x>\n`.
6. Loop until `ceil(size/64)` acks are in: while fewer than 192 bytes are
   unacknowledged and file data is left, read and send up to 64 bytes; read
   any bytes waiting. A `+` adds one ack; anything else reads the rest of
   the line (up to 1 s) and fails with it shown. 2.5 s without an ack fails
   with "Ack timeout".
7. Wait up to 5 s for a line: `0 OK` succeeds; anything else is shown as the
   error. No trailing `\r\n` after the data.
8. `mount 8 "<name>"\n`, wait for the prompt, then the load/run prompt as
   today.

Commands end in `\n` alone, as the script's do: a `\r\n` sent ahead of the
header leaves a stray byte for the board's header parser.

## Left to the builder

Helper shape (a read-line-with-timeout and wait-for-pattern helper over
`USBHostSerial`), exact message wording within the existing ones.

## Proof

- `npm test`; both firmware builds with memory reports.
- Hardware, with the go-ahead in session: TR board with the Meatloaf on its
  USB host port. Send a D64 and a D81, note the time against today's build,
  mount and load; and one failing case (e.g. no SD card in the Meatloaf) to
  see the error shown and the shell left clean.
