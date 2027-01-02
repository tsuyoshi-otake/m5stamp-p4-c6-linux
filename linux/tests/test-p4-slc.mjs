// SPDX-License-Identifier: GPL-2.0-only
// node linux/tests/test-p4-slc.mjs /path/to/www/pkg/esp_emu_bg.wasm
import assert from 'node:assert/strict';
import { runInNewContext } from 'node:vm';
import { readFileSync } from 'node:fs';
import { queuedPacket, slcCompletion } from '../../tools/p4-slc.mjs';

const binary = readFileSync(process.argv[2] || 0);
const memory = new WebAssembly.Memory({initial: 1});
const bytes = Buffer.from(memory.buffer);
const registers = new Map([[0, 0x40], [4, 0x10000], [12, 0x240ff], [64, 0x40820000],
                           [72, 0x40820200], [100, 0x140000]]);
let payload = Buffer.from('test payload');
const desc = Buffer.alloc(12);
desc.writeUInt32LE(0xc003000c);
desc.writeUInt32LE(0x40820100, 4);
const c6 = {
  __wbg_ptr: 0x800,
  read_memory(addr, n) {
    if (addr === 0x40820000 && n === 12) return desc;
    if (addr === 0x40820100 && n === payload.length) return payload;
    assert.equal(n, 4);
    assert(registers.has(addr-0x60017000));
    const b = Buffer.alloc(4);
    b.writeUInt32LE(registers.get(addr-0x60017000));
    return b;
  },
};
const map = [0, 4, 8, 12, 16, 32].map(n => n + 0x9938);
[...registers.values()].forEach((v, i) => bytes.writeUInt32LE(v, map[i]));
const req = {write: false, extended: true, function: 1, address: 0x1f800-12, readLen: 12};
const pending = queuedPacket(c6, req);
assert.deepEqual(pending.data, payload);
assert.throws(() => slcCompletion(c6, {memory}, Buffer.alloc(0)), /Unsupported/);
const complete = slcCompletion(c6, {memory}, binary);
for (const bad of [{write: true}, {extended: false}, {function: 0}, {address: 0}, {readLen: 16}])
  assert.equal(queuedPacket(c6, {...req, ...bad}), undefined);
for (const [off, value] of [[0, 0x4003000c], [0, 0xc0030001], [4, 0x4087fffe], [8, 1]]) {
  const save = desc.readUInt32LE(off);
  desc.writeUInt32LE(value, off);
  assert.equal(queuedPacket(c6, req), undefined);
  desc.writeUInt32LE(save, off);
}
// A rounded 38-byte reply must read exactly 38 bytes from guest memory.
const original = payload;
payload = Buffer.alloc(38, 5);
desc.writeUInt32LE(0xc0098026);
const padded = {...req, address: 0x1f800-38, readLen: 40};
assert.deepEqual(queuedPacket(c6, padded).data, Buffer.concat([payload, Buffer.alloc(2)]));
assert.equal(queuedPacket(c6, {...padded, readLen: 39}), undefined);
assert.equal(queuedPacket(c6, {...padded, address: 0x1f800-40}), undefined);
payload = original;
desc.writeUInt32LE(0xc003000c);
const reply = {ack: true, data: Buffer.alloc(12)};
const before = Buffer.from(bytes);
for (const bad of [{ack: false}, {data: Buffer.alloc(10)}, {data: Buffer.alloc(12, 1)}])
  assert.equal(complete(req, pending, {...reply, ...bad}), false);
registers.set(4, 0x30000); // already completed
assert.equal(complete(req, pending, reply), false);
registers.set(4, 0x10000);
registers.set(12, 0x40ff); // IRQ disabled
assert.equal(complete(req, pending, reply), false);
registers.set(12, 0x240ff);
payload[0] ^= 1;
assert.equal(complete(req, pending, reply), false);
payload[0] ^= 1;
bytes[map[3]] ^= 1;
assert.throws(() => complete(req, pending, reply), /Inconsistent/);
bytes[map[3]] ^= 1;
assert.deepEqual(bytes, before);
assert(!reply.data.some(Boolean));
assert.equal(complete(req, pending, reply), true);
assert.deepEqual(reply.data, payload);
before.writeUInt32LE(0x30000, map[1]);
assert.deepEqual(bytes, before);
console.log('PASS: C6 DMA bounds, ACK, stale data, version, register isolation and EOF');

// Run the actual hook and UART filter with an inert transport. Neither
// emulator needs to boot for the schedule and privacy checks.
const script = readFileSync(new URL('../../tools/p4-sdio.mjs', import.meta.url), 'utf8');
const hook = script.slice(script.indexOf('class C6Bridge'), script.indexOf('// Minimal PI4'));
const emit = script.slice(script.indexOf('function emit('), script.indexOf('// Reserve stdout'));
const lines = [];
const context = {
  SdioBridge: class { _send() {} }, cisRegisters: () => new Map(), queuedPacket,
  c6, log() {}, process: {stdout: {write: line => lines.push(line)}},
};
const bridge = runInNewContext(hook + emit + '\nnew C6Bridge()', context);
function direct(address, expected, ack=true) {
  const request = {address, function: 1, extended: false, write: false};
  const response = {correlationId: 17, ack, data: Uint8Array.of(0x71)};
  bridge._send(null, {sdioHostTransfer: {id: 17, transfer: request}});
  bridge._send(null, {busReply: response});
  assert.equal(bridge.readingCounter, expected);
  assert.deepEqual(response.data, Uint8Array.of(0x71));
}
direct(0x60, true);
direct(0x61, true);
direct(0x62, false);
direct(0x60, false, false);
direct(0x60, true);
direct(0x44, false);
context.emit('P4', 'M3-lab: SoftAP started (SSID: hidden-test-name, IP: test)\npsk=hidden\n');
assert.deepEqual(lines, ['P4 M3-lab: SoftAP started [redacted]\n', 'P4 [credentials redacted]\n']);
console.log('PASS: CMD52 scheduling, unchanged counter bytes and AP log redaction');
