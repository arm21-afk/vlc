import http from 'node:http';
import { randomBytes, randomInt } from 'node:crypto';
import { pathToFileURL } from 'node:url';
import { body, fail, json } from './common.js';

const alphabet = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
const token = () => randomBytes(32).toString('hex');
export function createRelay({ now = Date.now } = {}) {
  const rooms = new Map();
  const rates = new Map();
  function pause(room) {
    if (room.state.playing) room.state.position += Math.max(0, now() - room.state.at) / 1000;
    room.state.playing = false;
    room.state.at = now();
    room.mustPause = true;
  }
  function ready(room) {
    return [...room.members.values()].every(m => m.ready && now() - m.seen < 5000);
  }
  function media(value) {
    if (!value || !/^[a-f0-9]{64}$/.test(value.hash) || !Number.isSafeInteger(value.size) || value.size <= 0 || !Number.isFinite(value.duration) || value.duration <= 0) fail('A verified local media file is required');
    return { hash: value.hash, size: value.size, duration: value.duration };
  }
  const server = http.createServer(async (req, res) => {
    try {
      const path = new URL(req.url, 'http://relay').pathname;
      if (req.method === 'GET' && path === '/health') return json(res, 200, { ok: true });
      if (req.method !== 'POST') fail('Not found', 404);
      // Bound anonymous traffic and room allocation. Use a reverse proxy for public deployments.
      const ip = req.socket.remoteAddress;
      const bucket = rates.get(ip) || { at: now(), count: 0 };
      if (now() - bucket.at > 60000) { bucket.at = now(); bucket.count = 0; }
      rates.set(ip, bucket);
      if (++bucket.count > 1500) fail('Too many requests', 429);
      const data = await body(req);
      for (const [code, room] of rooms) if (now() - room.touched > 21600000) rooms.delete(code);
      for (const [key, value] of rates) if (now() - value.at > 120000) rates.delete(key);
      if (path === '/rooms') {
        if (rooms.size >= 1000) fail('Relay is full', 503);
        const file = media(data.media);
        let code;
        do { code = Array.from({ length: 8 }, () => alphabet[randomInt(alphabet.length)]).join(''); } while (rooms.has(code));
        const key = token();
        const memberId = token().slice(0, 16);
        rooms.set(code, { media: file, host: key, touched: now(), mustPause: false, guestCount: 0, messages: [], nextMessage: 1, members: new Map([[key, { id: memberId, label: 'Host', ready: true, seen: now() }]]), state: { position: 0, playing: false, at: now() } });
        return json(res, 201, { code, token: key, memberId, host: true, serverTime: now() });
      }
      const match = path.match(/^\/rooms\/([A-Z2-9]{8})\/(join|sync|leave|chat)$/);
      if (!match) fail('Not found', 404);
      const room = rooms.get(match[1]);
      if (!room) fail('Room not found or expired', 404);
      if (match[2] === 'join') {
        const file = media(data.media);
        if (file.hash !== room.media.hash || file.size !== room.media.size || Math.abs(file.duration - room.media.duration) > 1) fail('Video mismatch: everyone must select the exact same file and duration', 409);
        if (room.members.size >= 12) fail('Party is full', 409);
        const key = token();
        pause(room);
        const memberId = token().slice(0, 16);
        room.members.set(key, { id: memberId, label: `Guest ${++room.guestCount}`, ready: false, seen: now() });
        room.touched = now();
        return json(res, 200, { code: match[1], token: key, memberId, host: false, serverTime: now() });
      }
      const key = req.headers.authorization?.replace(/^Bearer /, '');
      const member = room.members.get(key);
      if (!member) fail('Invalid membership', 401);
      if (match[2] === 'chat') {
        if (typeof data.text !== 'string' || !data.text.trim() || data.text.length > 1000) fail('Messages must contain 1–1000 characters');
        if (member.lastChat !== undefined && now() - member.lastChat < 500) fail('Please wait a moment before sending another message', 429);
        const message = { id: room.nextMessage++, sender: member.id, label: member.label, text: data.text.trim(), at: now() };
        member.lastChat = now();
        room.messages.push(message);
        if (room.messages.length > 100) room.messages.shift();
        room.touched = now();
        return json(res, 201, { message });
      }
      if (match[2] === 'leave') {
        pause(room);
        if (key === room.host) rooms.delete(match[1]);
        else room.members.delete(key);
        return json(res, 200, { ok: true });
      }
      // Pause before refreshing timestamps so a reconnect cannot hide an outage.
      const wasReady = ready(room);
      if (!wasReady) pause(room);
      member.ready = data.ready === true;
      member.seen = now();
      room.touched = now();
      const allReady = ready(room);
      if (key === room.host && allReady && wasReady) {
        const s = data.state;
        if (!s || !Number.isFinite(s.position) || s.position < 0 || s.position > room.media.duration + 1 || !Number.isFinite(s.at) || Math.abs(s.at - now()) > 10000) fail('Invalid playback state');
        // A host must acknowledge the paused player before it can resume a safety pause.
        if (!room.mustPause || s.playing === false) {
          room.state = { position: s.position, playing: s.playing === true, at: Math.min(s.at, now()) };
          room.mustPause = false;
        }
      }
      if (!allReady) pause(room);
      const cursor = Number.isSafeInteger(data.chatCursor) && data.chatCursor >= 0 ? data.chatCursor : 0;
      return json(res, 200, { serverTime: now(), ready: allReady, forcedPause: room.mustPause || !wasReady || !allReady, members: room.members.size, state: room.state, messages: room.messages.filter(m => m.id > cursor), chatCursor: room.nextMessage - 1 });
    } catch (error) { json(res, error.status || 500, { error: error.status ? error.message : 'Internal relay error' }); }
  });
  server.requestTimeout = 10000;
  server.headersTimeout = 10000;
  return server;
}
if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const port = Number(process.env.PORT || 8787);
  createRelay().listen(port, process.env.HOST || '127.0.0.1', () => console.log(`Watch Party relay listening on ${port}`));
}
