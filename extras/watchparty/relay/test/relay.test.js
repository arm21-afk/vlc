import test from 'node:test';
import assert from 'node:assert/strict';
import { createRelay } from '../src/relay.js';
import { request } from '../src/common.js';

const media = { hash: 'a'.repeat(64), size: 1000, duration: 120 };
async function setup(t) {
  let clock = 1000000;
  const relay = createRelay({ now: () => clock });
  await new Promise(r => relay.listen(0, '127.0.0.1', r));
  t.after(() => new Promise(r => relay.close(r)));
  const base = `http://127.0.0.1:${relay.address().port}`;
  const host = await request(base + '/rooms', { media });
  const sync = (member, extra = {}) => request(`${base}/rooms/${host.code}/sync`, { ready: true, state: { position: 30, playing: true, at: clock }, ...extra }, { Authorization: `Bearer ${member.token}` });
  return { base, host, sync, advance: ms => { clock += ms; } };
}
test('room codes and credentials are generated; host timeline is authoritative', async t => {
  const { base, host, sync } = await setup(t);
  assert.match(host.code, /^[A-Z2-9]{8}$/);
  assert.equal(host.token.length, 64);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  await sync(guest);
  await sync(host, { state: { position: 30, playing: false, at: 1000000 } });
  await sync(host);
  const result = await sync(guest, { state: { position: 99, playing: false, at: 1000000 } });
  assert.equal(result.state.position, 30);
  assert.equal(result.state.playing, true);
  assert.equal(result.members, 2);
});
test('same duration with different bytes cannot join', async t => {
  const { base, host } = await setup(t);
  for (const changed of [{ hash: 'b'.repeat(64) }, { size: 999 }, { duration: 125 }]) {
    await assert.rejects(request(`${base}/rooms/${host.code}/join`, { media: { ...media, ...changed } }), { status: 409 });
  }
});
test('new unready guest pauses the timeline until everyone is ready', async t => {
  const { base, host, sync } = await setup(t);
  await sync(host);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  const waiting = await sync(host);
  assert.equal(waiting.ready, false);
  assert.equal(waiting.state.playing, false);
  await sync(guest);
  const resumed = await sync(host);
  assert.equal(resumed.ready, true);
});
test('disconnect freezes playback and reconnect cannot silently resume it', async t => {
  const { base, host, sync, advance } = await setup(t);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  await sync(guest);
  await sync(host, { state: { position: 30, playing: false, at: 1000000 } });
  await sync(host);
  advance(6000);
  const paused = await sync(host);
  assert.equal(paused.state.playing, false);
  assert.equal(paused.ready, false);
  const back = await sync(guest);
  assert.equal(back.forcedPause, true);
  assert.equal(back.state.playing, false);
});
test('media changes pause all participants', async t => {
  const { base, host, sync } = await setup(t);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  await sync(guest);
  await sync(host, { state: { position: 30, playing: false, at: 1000000 } });
  await sync(host);
  await sync(guest, { ready: false });
  const result = await sync(host);
  assert.equal(result.ready, false);
  assert.equal(result.state.playing, false);
});
test('membership is authenticated and host leaving closes the room', async t => {
  const { base, host, sync } = await setup(t);
  await assert.rejects(sync({ token: 'wrong' }), { status: 401 });
  await request(`${base}/rooms/${host.code}/leave`, {}, { Authorization: `Bearer ${host.token}` });
  await assert.rejects(sync(host), { status: 404 });
});
test('invalid timelines are rejected and inactive rooms expire', async t => {
  const { host, sync, advance } = await setup(t);
  await assert.rejects(sync(host, { state: { position: -1, playing: true, at: 1000000 } }), { status: 400 });
  advance(21600001);
  await assert.rejects(sync(host), { status: 404 });
});
test('stale host updates cannot undo a join or leave safety pause', async t => {
  const { base, host, sync } = await setup(t);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  await sync(guest);
  let result = await sync(host);
  assert.equal(result.state.playing, false);
  assert.equal(result.forcedPause, true);
  await sync(host, { state: { position: 30, playing: false, at: 1000000 } });
  assert.equal((await sync(host)).state.playing, true);
  await request(`${base}/rooms/${host.code}/leave`, {}, { Authorization: `Bearer ${guest.token}` });
  result = await sync(host);
  assert.equal(result.state.playing, false);
  assert.equal(result.forcedPause, true);
});
test('party members exchange chat without changing playback readiness or exposing credentials', async t => {
  const { base, host, sync } = await setup(t);
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  const chat = (member, text) => request(`${base}/rooms/${host.code}/chat`, { text }, { Authorization: `Bearer ${member.token}` });
  const first = await chat(host, ' Hello everyone! ');
  const second = await chat(guest, '<script>alert("hello")</script>');
  assert.equal(first.message.text, 'Hello everyone!');
  assert.equal(first.message.label, 'Host');
  assert.equal(first.message.sender, host.memberId);
  assert.equal(second.message.label, 'Guest 1');
  const received = await sync(guest);
  assert.deepEqual(received.messages, [first.message, second.message]);
  assert.equal(received.state.playing, false);
  assert.equal(JSON.stringify(received.messages).includes(host.token), false);
  assert.deepEqual((await sync(host, { chatCursor: first.message.id })).messages, [second.message]);
  assert.deepEqual((await sync(guest, { chatCursor: received.chatCursor })).messages, []);
});
test('chat rejects strangers, departed members, invalid messages, and rapid sends', async t => {
  const { base, host } = await setup(t);
  const url = `${base}/rooms/${host.code}/chat`;
  const send = (text, key = host.token) => request(url, { text }, { Authorization: `Bearer ${key}` });
  await assert.rejects(send('hi', 'invalid'), { status: 401 });
  for (const text of ['', '   ', 'x'.repeat(1001), 123]) await assert.rejects(send(text), { status: 400 });
  await send('valid');
  await assert.rejects(send('too soon'), { status: 429 });
  const guest = await request(`${base}/rooms/${host.code}/join`, { media });
  await request(`${base}/rooms/${host.code}/leave`, {}, { Authorization: `Bearer ${guest.token}` });
  await assert.rejects(send('after leaving', guest.token), { status: 401 });
});
test('chat stays inside its room and retains only the latest 100 messages', async t => {
  const { base, host, sync, advance } = await setup(t);
  for (let i = 1; i <= 105; i++) {
    await request(`${base}/rooms/${host.code}/chat`, { text: `Message ${i}` }, { Authorization: `Bearer ${host.token}` });
    advance(500);
  }
  const history = await sync(host);
  assert.equal(history.messages.length, 100);
  assert.equal(history.messages[0].id, 6);
  assert.equal(history.messages.at(-1).id, 105);
  const other = await request(base + '/rooms', { media });
  await assert.rejects(request(`${base}/rooms/${other.code}/chat`, { text: 'wrong room' }, { Authorization: `Bearer ${host.token}` }), { status: 401 });
  const otherHistory = await request(`${base}/rooms/${other.code}/sync`, { ready: false }, { Authorization: `Bearer ${other.token}` });
  assert.deepEqual(otherHistory.messages, []);
});
