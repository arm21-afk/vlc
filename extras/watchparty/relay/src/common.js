export function fail(message, status = 400) {
  throw Object.assign(new Error(message), { status });
}
export function json(res, status, data) {
  res.writeHead(status, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
  res.end(JSON.stringify(data));
}
export async function body(req) {
  let raw = '';
  for await (const chunk of req) {
    raw += chunk;
    if (raw.length > 16384) fail('Request too large', 413);
  }
  try { return JSON.parse(raw || '{}'); } catch { fail('Invalid JSON'); }
}
export async function request(url, data, headers = {}) {
  const response = await fetch(url, {
    method: data === undefined ? 'GET' : 'POST',
    headers: { 'Content-Type': 'application/json', ...headers },
    body: data === undefined ? undefined : JSON.stringify(data),
    signal: AbortSignal.timeout(3500),
    redirect: 'error',
  });
  const result = await response.json();
  if (!response.ok) fail(result.error || `HTTP ${response.status}`, response.status);
  return result;
}
