#!/usr/bin/env node
// WebSocket <-> UDP bridge for the browser Warfork client (source/qcommon/net_ws.c).
//
// A browser can't send UDP, so the client sends each datagram as one binary WebSocket message
// and this relays it. Every message, both ways, is
//
//   [u8 n][n bytes "host:port"][datagram]
//
// Each WebSocket gets its own UDP socket, so to a server every browser is a separate client.
//
// Usage: node ws-bridge.mjs [--listen 127.0.0.1:27961] [--allow host:port,host:port]
//
// Listening anywhere but loopback needs --allow: an open bridge would let any web page send
// UDP anywhere from this machine.
//
// No dependencies: the WebSocket server side (RFC 6455) is the small subset browsers use.

import http from 'node:http';
import dgram from 'node:dgram';
import dns from 'node:dns/promises';
import crypto from 'node:crypto';

const args = process.argv.slice(2);
const opt = (name, def) => { const i = args.indexOf(name); return i >= 0 ? args[i + 1] : def; };
const [listenHost, listenPort] = splitHostPort(opt('--listen', '127.0.0.1:27961'));
const allow = opt('--allow', '') ? new Set(opt('--allow').split(',').map((s) => s.trim().toLowerCase())) : null;
const loopback = listenHost === '127.0.0.1' || listenHost === 'localhost' || listenHost === '::1';
if (!allow && !loopback) {
  console.error('Listening on ' + listenHost + ' needs --allow host:port[,...] (the servers browsers may reach)');
  process.exit(1);
}

function splitHostPort(s) {
  const i = s.lastIndexOf(':');
  return i < 0 ? [s, 0] : [s.slice(0, i), parseInt(s.slice(i + 1), 10)];
}

// "host:port" -> {address, port}, cached for a minute
const resolved = new Map();
async function resolve(target) {
  const hit = resolved.get(target);
  if (hit && hit.until > Date.now()) return hit.value;
  const [host, port] = splitHostPort(target);
  if (!port) throw new Error('no port');
  const { address } = await dns.lookup(host, { family: 4 });
  const value = { address, port };
  resolved.set(target, { value, until: Date.now() + 60000 });
  return value;
}

const server = http.createServer((req, res) => {
  res.writeHead(426, { 'content-type': 'text/plain' });
  res.end('Warfork WebSocket bridge: connect with a WebSocket\n');
});

server.on('upgrade', (req, sock) => {
  const key = req.headers['sec-websocket-key'];
  if (!key || (req.headers.upgrade || '').toLowerCase() !== 'websocket') return sock.destroy();
  const accept = crypto.createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  sock.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n' +
             'Sec-WebSocket-Accept: ' + accept + '\r\n\r\n');
  sock.setNoDelay(true);
  bridge(sock, req.socket.remoteAddress);
});

function bridge(sock, who) {
  const udp = dgram.createSocket('udp4');
  const names = new Map(); // "ip:port" the server answers from -> the "host:port" the client used
  let buf = Buffer.alloc(0), closed = false;
  console.log(`[${who}] connected`);

  const close = () => {
    if (closed) return;
    closed = true;
    udp.close();
    sock.destroy();
    console.log(`[${who}] disconnected`);
  };

  udp.on('message', (data, rinfo) => {
    const name = names.get(rinfo.address + ':' + rinfo.port);
    if (!name) return; // only answers from servers this client sent to
    const addr = Buffer.from(name);
    sendFrame(sock, Buffer.concat([Buffer.from([addr.length]), addr, data]));
  });
  udp.on('error', (e) => { console.error(`[${who}] udp: ${e.message}`); close(); });
  sock.on('close', close);
  sock.on('error', close);

  sock.on('data', (chunk) => {
    buf = buf.length ? Buffer.concat([buf, chunk]) : chunk;
    for (;;) {
      const f = parseFrame(buf);
      if (!f) break;
      buf = buf.subarray(f.size);
      if (f.opcode === 0x8) { sock.end(Buffer.from([0x88, 0])); return close(); }
      if (f.opcode === 0x9) { sendFrame(sock, f.payload, 0xA); continue; }
      if (f.opcode !== 0x2 || f.payload.length < 1) continue;
      const n = f.payload[0];
      if (f.payload.length < 1 + n) continue;
      const target = f.payload.subarray(1, 1 + n).toString().toLowerCase();
      const data = f.payload.subarray(1 + n);
      if (allow && !allow.has(target)) continue;
      resolve(target).then(({ address, port }) => {
        names.set(address + ':' + port, target);
        if (!closed) udp.send(data, port, address);
      }).catch((e) => console.error(`[${who}] can't resolve ${target}: ${e.message}`));
    }
  });
}

// one complete client frame from the start of buf, or null if it isn't all here yet
function parseFrame(buf) {
  if (buf.length < 2) return null;
  const opcode = buf[0] & 0x0f, masked = buf[1] & 0x80;
  let len = buf[1] & 0x7f, off = 2;
  if (len === 126) { if (buf.length < 4) return null; len = buf.readUInt16BE(2); off = 4; }
  else if (len === 127) { if (buf.length < 10) return null; len = Number(buf.readBigUInt64BE(2)); off = 10; }
  const maskOff = off;
  if (masked) off += 4;
  if (buf.length < off + len) return null;
  const payload = Buffer.from(buf.subarray(off, off + len));
  if (masked) for (let i = 0; i < len; i++) payload[i] ^= buf[maskOff + (i & 3)];
  return { opcode, payload, size: off + len };
}

function sendFrame(sock, payload, opcode = 0x2) {
  if (sock.destroyed) return;
  const len = payload.length;
  const head = len < 126 ? Buffer.from([0x80 | opcode, len])
    : len < 65536 ? Buffer.from([0x80 | opcode, 126, len >> 8, len & 0xff])
    : (() => { const h = Buffer.alloc(10); h[0] = 0x80 | opcode; h[1] = 127; h.writeBigUInt64BE(BigInt(len), 2); return h; })();
  sock.write(Buffer.concat([head, payload]));
}

server.listen(listenPort, listenHost, () => {
  console.log(`Warfork WebSocket bridge on ws://${listenHost}:${listenPort}/` +
              (allow ? ` (servers: ${[...allow].join(', ')})` : ' (any server)'));
});
