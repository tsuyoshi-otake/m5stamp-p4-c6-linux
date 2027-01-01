// Run beside www/ from Espressif's esp-emu 1.7.0 WASM archive under Node.js.
// The Python launcher supplies the images and owns the deadline and verdict.
import { existsSync, readFileSync } from 'node:fs';
import { initSync, WasmEmulator } from './www/pkg/esp_emu.js';
import { CosimPump, unpackFrame } from './www/cosim.js';
import { SdioBridge } from './www/sdio-bridge.js';
import pb from './www/vendor/esp_cosim_pb.js';

const board = process.argv[2];
if (!['stamp', 'tab5'].includes(board)) throw Error('Expected stamp or tab5');
const tab5 = board === 'tab5';
const { EmulatorMessage, BusOp, ProtoVersion } = pb.esp_cosim.v1;
const log = msg => process.stdout.write('BRIDGE ' + msg + '\n');
function fail(reason) {
  console.error('failure:', reason?.message || String(reason));
  process.exit(1);
}

// The emulated C6 returns 00 00 00 at CCCR 0x09 and has no CIS ROM.
// Supply a minimal SDIO card description, including MANFID and FUNCE tuples.
// Pointer locations and IDs follow the ESP32-C6 TRM sections 34.5 and 34.9.
// The bridge still forwards each transaction to the guest C6. It only fills
// successful function-0 metadata reads. Never replace a failed transaction.
function cisRegisters() {
  const map = new Map();
  function put(addr, values) {
    values.forEach((val, i) => map.set(addr + i, val));
  }
  for (let fn = 0; fn <= 2; fn++) {
    put(0x100 * fn + 9, [0, 0x10 + fn, 0]);
    const id = fn === 2 ? 0x77 : 0x66;
    const ext = fn ? new Uint8Array(42) : [0, 0, 2, 0x32];
    if (fn) {
      ext[0] = 1;
      ext[13] = 2; // 512-byte maximum block size (little endian)
      ext[28] = 100; // 100 x 10 ms enable timeout
    }
    put(0x1000 + fn * 0x100, [0x20, 4, 0x92, 0, id, id, 0x22, ext.length, ...ext, 0xff]);
  }
  map.set(0x200, 2);
  return map;
}

// _send is the frame hook in the pinned bridge. Keep traffic and payloads
// private. Report only transfer sizes and whether each read contained data.
// On 1.7.0 the SDIO slave can acknowledge the port read with all zeros.
// Use the actual packet queued by this C6, never a canned boot event.
// C6 SLC0RX_LINK_ADDR, sdio_slave_ll.h and the SLC2 descriptor format.
function queuedPacket(c6, req) {
  if (req.write || !req.extended || req.function !== 1 ||
      req.address + req.readLen !== 0x1f800 || req.readLen < 12 || req.readLen > 4096) return;
  const inRam = (addr, len) => addr >= 0x40800000 && addr + len <= 0x40880000;
  const head = Buffer.from(c6.read_memory(0x60017040, 4)).readUInt32LE();
  if (!inRam(head, 12) || head % 4) return;
  const desc = Buffer.from(c6.read_memory(head, 12));
  const flags = desc.readUInt32LE();
  const length = (flags >>> 14) & 0x3fff;
  const buffer = desc.readUInt32LE(4);
  if (length !== req.readLen || length > (flags & 0x3fff) || !inRam(buffer, length) ||
      (flags >>> 30) !== 3 || desc.readUInt32LE(8)) return;
  return c6.read_memory(buffer, length);
}

class C6Bridge extends SdioBridge {
  cis = cisRegisters();
  pending = new Map();
  direct = 0;
  extended = 0;
  _send(port, message) {
    const transfer = message.sdioHostTransfer;
    if (transfer) {
      const req = transfer.transfer;
      this.pending.set(String(transfer.id), {req, queued: queuedPacket(c6, req)});
    }
    const reply = message.busReply;
    if (reply) {
      const key = String(reply.correlationId);
      const {req, queued} = this.pending.get(key) || {};
      this.pending.delete(key);
      if (!req) fail('Unmatched SDIO reply');
      if (!req.extended) {
        this.direct++;
        if (reply.ack && !req.write && req.function === 0 && this.cis.has(req.address))
          reply.data = Uint8Array.of(this.cis.get(req.address));
        if (this.direct === 1 || this.direct === 64)
          log(`CMD52 count=${this.direct} ack=${Number(reply.ack)}`);
      } else {
        this.extended++;
        if (reply.ack && queued && reply.data?.length === queued.length &&
            queued.some(Boolean) && !reply.data.some(Boolean)) {
          reply.data = queued;
          log(`C6 DMA descriptor supplied ${queued.length} bytes`);
        }
        const payload = req.write ? req.data : reply.data;
        const nonzero = Number(payload?.some(b => b !== 0) || false);
        log(`CMD53 count=${this.extended} cmd52=${this.direct} fn=${req.function}` +
            ` dir=${req.write ? 'write' : 'read'} address=0x${req.address.toString(16)}` +
            ` ack=${Number(reply.ack)} length=${payload?.length || 0} nonzero=${nonzero}`);
      }
    }
    super._send(port, message);
  }
}

// Minimal PI4IOE5V6408 register latches for the Tab5 boot shim. The shim
// checks I2C acknowledgements before setting GPIO15 and routing the SDIO bus.
// No screen, charger, touch or analog rail behaviour is simulated here.
function expander(addr) {
  const {port1, port2} = new MessageChannel();
  const regs = new Uint8Array(256);
  let pointer = 0;
  function send(message) {
    port1.postMessage(EmulatorMessage.encode(EmulatorMessage.create(message)).finish());
  }
  port1.onmessage = ({data}) => {
    const {topic, payload} = unpackFrame(new Uint8Array(data));
    if (!topic.startsWith('@')) return;
    const msg = EmulatorMessage.decode(payload);
    if (msg.registerAck && !msg.registerAck.accepted) fail(msg.registerAck.rejectReason);
    const req = msg.busRequest;
    if (!req?.i2c) return;
    const i2c = req.i2c;
    if (i2c.addr !== addr) fail('I2C address mismatch');
    if (i2c.write.length) {
      pointer = i2c.write[0];
      for (const value of i2c.write.subarray(1)) {
        if (pointer === 1 && value === 255) regs.fill(0);
        else regs[pointer] = value;
        pointer = (pointer + 1) & 255;
      }
    }
    const bytes = new Uint8Array(i2c.readLen);
    for (let i = 0; i < bytes.length; i++) {
      bytes[i] = regs[pointer];
      pointer = (pointer + 1) & 255;
    }
    send({busReply: {correlationId: req.correlationId, ack: true, data: bytes, op: BusOp.BUS_OP_I2C}});
  };
  send({register: {protoVersion: ProtoVersion.PROTO_VERSION_CURRENT, name: 'pi4-' + addr,
        claims: [{i2c: {addr, sclPin: 32, sdaPin: 31}}]}});
  return port2;
}

function emit(chip, text) {
  for (const s of text.replaceAll('\r', '').split('\n')) {
    if (!s) continue;
    const line = /credential|pass(word|phrase|wd)|ssid\s*[:=]|psk\s*[:=]|secret|private key/i.test(s)
      ? '[credentials redacted]' : s;
    process.stdout.write(chip + ' ' + line + '\n');
    if (chip === 'P4' && (line.startsWith('~ # ') ||
        line === 'M5 console ready - type a command or press Enter')) {
      process.stdout.write('', () => process.exit(0));
    }
  }
}

// Reserve stdout for structured chip/bridge events. The WASM package logs
// its own setup information via console.log, independent of the two UARTs.
console.log = () => {};
console.warn = (...args) => emit('BRIDGE WARN', args.join(' '));
console.error = (...args) => emit('BRIDGE ERROR', args.join(' '));
initSync({module: readFileSync('./www/pkg/esp_emu_bg.wasm')});
const p4 = new WasmEmulator('esp32p4');
p4.load_rom_elf(readFileSync('rev0.elf'));
p4.load_efuse(readFileSync('rev1.3.efuse'));
p4.set_psram_size(32 * 1024 * 1024);
p4.set_console('usb-jtag');
p4.set_boot_from_rom(true);
p4.load_firmware(readFileSync('p4.bin'));

const c6 = new WasmEmulator('esp32c6');
c6.load_default_rom();
c6.set_boot_from_rom(true);
c6.load_firmware(readFileSync('c6.bin'));
if (existsSync('c6.elf')) c6.load_app_elf(readFileSync('c6.elf'));

const resetPin = tab5 ? 15 : 42;
const bridge = new C6Bridge({resetPin, onError: fail});
const parts = {sdio: bridge.hostPort};
if (tab5) {
  parts.exp0 = expander(0x43);
  parts.exp1 = expander(0x44);
}
const host = new CosimPump(p4, parts);
const slave = new CosimPump(c6, {sdio: bridge.slavePort});
const ready = await Promise.all([host.waitForDevice(), slave.waitForDevice()]);
if (!ready.every(Boolean)) fail('Virtual parts did not attach');
log(`CIS=synthetic reset_gpio=${resetPin} expanders=${tab5 ? '0x43,0x44' : 'none'}`);
slave.start(text => emit('C6', text), fail, {batchInstructions: 50000});
host.start(text => emit('P4', text), fail, {
  batchInstructions: 50000,
  onBatch() {
    // CosimPump keeps an unterminated prompt until the next newline.
    if (host._out === '~ # ') {
      emit('P4', host._out);
      host._out = '';
    }
  },
});
