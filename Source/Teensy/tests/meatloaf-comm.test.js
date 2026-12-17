// SPDX-License-Identifier: MIT
// MountDxxFile() (MeatloafComm.ino) sending a Dxx to a Meatloaf with its console "rx" command,
// against the fake console in meatloaf_harness.cpp.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'meatloaf-'));
  fs.writeFileSync(path.join(dir, 'CRC32.h'), '');
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
    '-Wno-format', // uint32_t is unsigned long on Teensy, unsigned int here: the firmware's %lu is right there
    '-I', dir, '-I', path.join(import.meta.dirname, '..'), '-o', harnessPath,
    path.join(import.meta.dirname, 'meatloaf_harness.cpp')], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(...setup) {
  const ran = spawnSync(harness(), { input: [...setup, 'run'].join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const lines = ran.stdout.split('\n').filter(Boolean);
  const value = (key) => Number(lines.find((l) => l.startsWith(key + ' '))?.split(' ')[1]);
  return {
    lines,
    cmds: lines.filter((l) => l.startsWith('cmd ')).map((l) => l.slice(4)),
    msgs: lines.filter((l) => l.startsWith('msg ')).map((l) => l.slice(4)),
    scratch: value('scratch'), maxInflight: value('maxinflight'), elapsed: value('elapsed'), shell: value('shell'),
  };
}

const fileBytes = (n) => Buffer.from(Array.from({ length: n }, (_, i) => (i * 7 + 3) & 0xff));
const crcHex = (n) => (zlib.crc32(fileBytes(n)) >>> 0).toString(16).padStart(8, '0');

function assertSent(n) {
  const r = run(`file ${n}`);
  assert.equal(r.scratch, 1, r.lines.join('\n'));
  const real = r.cmds.filter((c) => c !== '');
  assert.deepEqual(real, ['iec', 'cd ^sd/.cache', 'rx "test.d64"', 'mount 8 "test.d64"']);
  assert.ok(r.lines.includes(`header ${n} ${crcHex(n)}`), r.lines.join('\n'));
  assert.ok(r.lines.includes(`data ${crcHex(n)} ${n}`), r.lines.join('\n'));
  assert.ok(!r.lines.some((l) => l.startsWith('stray ')), r.lines.join('\n'));
  return r;
}

test('sends a 1000-byte file in a window of at most 192 bytes and mounts it', { skip }, () => {
  const r = assertSent(1000);
  assert.ok(r.maxInflight > 64 && r.maxInflight <= 192, `maxinflight ${r.maxInflight}`);
});

test('sends a file of a whole number of 64-byte chunks', { skip }, () => { assertSent(4096); });

test('sends an empty file', { skip }, () => { assertSent(0); });

test('an rx the board refuses shows its error, sends no more than the window, and mounts nothing', { skip }, () => {
  const r = run('file 20000', 'openerror');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => m.includes("2 Error: Can't open file!")), r.msgs.join('\n'));
  assert.ok(!r.cmds.some((c) => c.startsWith('mount')));
  assert.ok(r.shell <= 192 + `20000 ${crcHex(20000)}\n`.length, `shell ${r.shell}`);
});

test('a board that stops acking is given up on after 2.5 s, not sooner', { skip }, () => {
  const r = run('file 20000', 'stall 640');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => /Ack timeout/i.test(m)), r.msgs.join('\n'));
  assert.ok(r.elapsed >= 2500 && r.elapsed < 3500, `elapsed ${r.elapsed}`);
  assert.ok(!r.cmds.some((c) => c.startsWith('mount')));
});

test('a 1.5 s pause in acks (an SD write; 0.8 s seen) does not fail the transfer', { skip }, () => {
  const r = run('file 20000', 'delay 16384 1500');
  assert.equal(r.scratch, 1, r.msgs.join('\n'));
});

test("the board's checksum mismatch is shown and nothing is mounted", { skip }, () => {
  const r = run('file 1000', 'badcrc');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => m.includes('Checksum mismatch')), r.msgs.join('\n'));
  assert.ok(!r.cmds.some((c) => c.startsWith('mount')));
});

test('no console prompt: asks for a Meatloaf reset and sends no rx', { skip }, () => {
  const r = run('file 1000', 'silent');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => m.includes('Reset ML and retry')), r.msgs.join('\n'));
  assert.ok(!r.lines.some((l) => l.startsWith('header')));
});

test('after a failed rx, the next <Shift-M> sends and mounts the file', { skip }, () => {
  for (const failure of ['openerror', 'badcrc', 'lose 640']) {
    const r = run('file 1000', failure, 'run', 'clear', 'wait 5000');
    const scratch = r.lines.filter((l) => l.startsWith('scratch ')).map((l) => Number(l.split(' ')[1]));
    assert.deepEqual(scratch, [0, 1], `${failure}\n${r.lines.join('\n')}`);
    assert.ok(r.cmds.includes('mount 8 "test.d64"'), `${failure}\n${r.lines.join('\n')}`);
  }
});

test("bytes lost on the line: the board's receive timeout is shown and nothing is mounted", { skip }, () => {
  const r = run('file 20000', 'lose 640');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => m.includes('3 Error: Receive Timeout at 640 bytes')), r.msgs.join('\n'));
  assert.ok(!r.cmds.some((c) => c.startsWith('mount')));
});

test('device 8 not active on the Meatloaf: says so and sends nothing', { skip }, () => {
  const r = run('file 1000', 'dev8off');
  assert.equal(r.scratch, 0);
  assert.ok(r.msgs.some((m) => /device 8 not enabled/i.test(m)), r.msgs.join('\n'));
  assert.deepEqual(r.cmds.filter((c) => c !== ''), ['iec']);
});
