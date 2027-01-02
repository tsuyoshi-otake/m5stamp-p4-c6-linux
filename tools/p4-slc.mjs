// SPDX-License-Identifier: GPL-2.0-only
// ESP-EMU v1.7.0 can acknowledge a FIFO read with zero bytes while
// leaving the SLC2 descriptor pending and RX_EOF clear. Complete only an
// acknowledged single-descriptor read of data queued by this C6.
import { createHash } from 'node:crypto';

const SLC = 0x60017000;
const RX_EOF = 1 << 17;
const wasmHash = '546b05685b62ce256f4ec2cd70bf5c29c024458513dea13e90d62103f7c26f9e';

function word(chip, offset) {
  return Buffer.from(chip.read_memory(SLC + offset, 4)).readUInt32LE();
}

export function queuedPacket(c6, req) {
  if (req.write || !req.extended || req.function !== 1 ||
      req.readLen < 12 || req.readLen > 4096) return;
  const inRam = (addr, len) => addr >= 0x40800000 && addr + len <= 0x40880000;
  const head = word(c6, 0x40);
  if (!inRam(head, 12) || head % 4) return;
  const desc = Buffer.from(c6.read_memory(head, 12));
  const flags = desc.readUInt32LE();
  const length = (flags >>> 14) & 0x3fff;
  const buffer = desc.readUInt32LE(4);
  // ESP-Hosted addresses the FIFO using the exact payload length. Linux
  // can round a final CMD53 to four bytes (e.g. a 38-byte GET_MAC reply).
  if (length < 12 || req.address + length !== 0x1f800 ||
      (req.readLen !== length && req.readLen !== ((length + 3) & ~3)) ||
      length > (flags & 0x3fff) || !inRam(buffer, length) ||
      (flags >>> 30) !== 3 || desc.readUInt32LE(8)) return;
  const packet = c6.read_memory(buffer, length);
  if (packet.length !== length) return;
  const data = Buffer.alloc(req.readLen);
  data.set(packet); // never read beyond the C6 buffer to obtain padding
  return {head, buffer, data};
}

export function slcCompletion(c6, wasm, binary) {
  // This offset belongs only to the exact binary pinned by p4linux.py.
  // Stop on any ABI mismatch. Never guess an offset from RAM contents.
  if (createHash('sha256').update(binary).digest('hex') !== wasmHash)
    throw Error('Unsupported ESP-EMU SLC layout');
  return (req, queued, reply) => {
    if (!reply.ack || !queued || reply.data?.length !== queued.data.length ||
        reply.data.some(Boolean) || !queued.data.some(Boolean)) return false;
    const live = queuedPacket(c6, req);
    if (!live || live.head !== queued.head || live.buffer !== queued.buffer ||
        !live.data.equals(queued.data)) return false;

    // SLC0RX_LINK_ADDR and RX_EOF follow sdio_slave_ll_send_start/done.
    // No public MMIO write API in this version. Verify the private SLC
    // fields against the emulated peripheral before touching INT_RAW.
    const ptr = c6.__wbg_ptr;
    const regs = [0, 4, 12, 64, 72, 100].map(off => word(c6, off));
    const [, raw, enable, head] = regs;
    if (!(enable & RX_EOF) || (raw & RX_EOF) || head !== live.head) return false;
    const memory = Buffer.from(wasm.memory.buffer);
    const base = ptr + 0x9138;
    if (!Number.isSafeInteger(ptr) || ptr <= 0 || ptr % 4 || base + 36 > memory.length ||
        ![0, 4, 8, 12, 16, 32].every((off, i) => memory.readUInt32LE(base + off) === regs[i]))
      throw Error('Inconsistent ESP-EMU SLC register mapping');
    reply.data = live.data;
    memory.writeUInt32LE((raw | RX_EOF) >>> 0, base + 4);
    return true;
  };
}
