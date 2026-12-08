// abx-log-relay: a Cloudflare Worker that takes the launcher's opt-in run logs and commits them to the private log repository (env.LOG_REPO) with a
// token that only the Worker holds (the secret GITHUB_TOKEN), so players need no GitHub account or token of their own. See README.md for the setup.
//
//   GET  /v1/health   -> {ok:true}
//   POST /v1/log      body: the gzipped log (starts 1f 8b, at most MAX_BYTES)  -> logs/<device>/<YYYY-MM-DD>/<install id first 8>-<log name>.gz
//   POST /v1/summary  body: UTF-8 text (at most 64 KiB)                         -> logs/<device>/<YYYY-MM-DD>/<install id first 8>-<log name>.summary.txt
//
// Both POSTs need X-Relay-App: banana-native (else 403), X-Install (the app's random install id, 8-32 hex digits) and X-Log-Name (ends .log or .txt);
// X-Device and X-Build are optional. Answers are JSON: {ok:true,path} or {ok:false,error}. The token is never echoed and bodies are never logged.
// X-Relay-App is not a secret (it ships in the APK): it only turns away stray traffic; the rate limits below bound what anyone else can send.

const APP = 'banana-native';
const SUMMARY_MAX = 64 * 1024;
const HOUR_MS = 60 * 60 * 1000;
const PER_IP_HOUR = 40;        // requests per client IP per hour (a log and its summary are 2: about 20 uploads)
const PER_INSTALL_HOUR = 40;   // the same per install id

// Soft limit kept per isolate (Cloudflare runs many, and recycles them): key -> timestamps of recent requests
const recent = new Map();

function json(status, obj) {
  return new Response(JSON.stringify(obj), { status, headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' } });
}

const fail = (status, error) => json(status, { ok: false, error });

/** Keeps [A-Za-z0-9._-] (anything else becomes _), at most max characters, no leading dot (no '.', '..' or hidden names in the path) */
function clean(v, max) {
  let s = String(v || '').trim().replace(/[^A-Za-z0-9._-]/g, '_').slice(0, max);
  return s.replace(/^\.+/, (m) => '_'.repeat(m.length));
}

function cleanBuild(v) {
  const s = String(v || '').trim().replace(/[^A-Za-z0-9._+ -]/g, '_').replace(/\s+/g, ' ').slice(0, 120);
  return s || 'unknown';
}

/** True when key is still under limit within the last hour (and counts this request) */
function memAllow(key, limit, now) {
  const list = (recent.get(key) || []).filter((t) => now - t < HOUR_MS);
  if (list.length >= limit) { recent.set(key, list); return false; }
  list.push(now);
  recent.set(key, list);
  if (recent.size > 5000) {   // keep the map small: drop keys with nothing in the last hour
    for (const [k, v] of recent) if (!v.length || now - v[v.length - 1] >= HOUR_MS) recent.delete(k);
  }
  return true;
}

/** The KV counter (binding RATE, optional): one key per hour window; KV is eventually consistent, so this is a soft limit across isolates too */
async function kvAllow(kv, key, limit, now) {
  const k = `rl:${key}:${Math.floor(now / HOUR_MS)}`;
  const n = parseInt((await kv.get(k)) || '0', 10) || 0;
  if (n >= limit) return false;
  await kv.put(k, String(n + 1), { expirationTtl: 2 * 60 * 60 });
  return true;
}

async function allow(env, key, limit) {
  const now = Date.now();
  if (!memAllow(key, limit, now)) return false;
  if (env.RATE) {
    try { return await kvAllow(env.RATE, key, limit, now); } catch (e) { return true; }   // a KV hiccup does not block uploads; the in-memory limit still holds
  }
  return true;
}

/** Reads the body up to max bytes; null when it is longer */
async function readCapped(request, max) {
  const len = request.headers.get('content-length');
  if (len !== null && Number(len) > max) return null;
  if (!request.body) return new Uint8Array(0);
  const reader = request.body.getReader();
  const parts = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    total += value.byteLength;
    if (total > max) { try { await reader.cancel(); } catch (e) { /* ignore */ } return null; }
    parts.push(value);
  }
  const out = new Uint8Array(total);
  let at = 0;
  for (const p of parts) { out.set(p, at); at += p.byteLength; }
  return out;
}

/** Base64 of the bytes, in chunks (a multiple of 3 bytes each, so the pieces join without padding in between) to stay clear of argument-count limits */
function base64(bytes) {
  const CHUNK = 3 * 8192;
  const out = [];
  for (let i = 0; i < bytes.length; i += CHUNK) {
    const sub = bytes.subarray(i, Math.min(i + CHUNK, bytes.length));
    let bin = '';
    for (let j = 0; j < sub.length; j += 4096) bin += String.fromCharCode.apply(null, sub.subarray(j, Math.min(j + 4096, sub.length)));
    out.push(btoa(bin));
  }
  return out.join('');
}

/** PUT /repos/{repo}/contents/{path}; null when created (or a file is already there: the same log sent twice), else a short reason */
async function putFile(env, path, bytes, message) {
  if (!env.GITHUB_TOKEN) return 'relay not configured';
  const url = `https://api.github.com/repos/${env.LOG_REPO}/contents/${path.split('/').map(encodeURIComponent).join('/')}`;
  let r;
  try {
    r = await fetch(url, {
      method: 'PUT',
      headers: {
        'Authorization': `Bearer ${env.GITHUB_TOKEN}`,
        'User-Agent': 'abx-log-relay',
        'Accept': 'application/vnd.github+json',
        'X-GitHub-Api-Version': '2022-11-28',
        'Content-Type': 'application/json',
      },
      body: JSON.stringify({ message, content: base64(bytes) }),
    });
  } catch (e) {
    return 'github unreachable';
  }
  if (r.status === 201 || r.status === 200) return null;
  if (r.status === 422) return null;   // "sha wasn't supplied": the path exists already (log names carry their time, so it is this log)
  return `github ${r.status}`;         // the status only: GitHub's body is not passed on
}

async function upload(request, env, kind) {
  if (request.headers.get('x-relay-app') !== APP) return fail(403, 'forbidden');

  const ip = request.headers.get('cf-connecting-ip') || 'noip';
  const install = String(request.headers.get('x-install') || '').toLowerCase().replace(/[^a-f0-9]/g, '');
  if (!(await allow(env, `ip:${ip}`, PER_IP_HOUR))) return fail(429, 'rate limited');
  if (install.length < 8 || install.length > 32) return fail(400, 'bad X-Install');
  if (!(await allow(env, `in:${install}`, PER_INSTALL_HOUR))) return fail(429, 'rate limited');

  const device = clean(request.headers.get('x-device'), 40) || 'unknown';
  const name = clean(request.headers.get('x-log-name'), 100);
  if (!/^.+\.(log|txt)$/.test(name)) return fail(400, 'bad X-Log-Name');
  const build = cleanBuild(request.headers.get('x-build'));

  let bytes;
  if (kind === 'log') {
    // MAX_BYTES (8 MiB) needs the Workers Paid plan: base64 plus JSON of the body costs CPU time (about 125 ms for 8 MiB), and the Free plan's 10 ms
    // per request is used up by a log of roughly 300-500 KB, which Cloudflare then ends with error 1102 (an HTML 503). See README.md, Plan and size cap.
    const max = parseInt(env.MAX_BYTES || '1048576', 10) || 1048576;
    bytes = await readCapped(request, max);
    if (bytes === null) return fail(413, 'too large');
    if (bytes.length < 2 || bytes[0] !== 0x1f || bytes[1] !== 0x8b) return fail(400, 'not gzip');
  } else {
    bytes = await readCapped(request, SUMMARY_MAX);
    if (bytes === null) return fail(413, 'too large');
    if (!bytes.length) return fail(400, 'empty');
    try { new TextDecoder('utf-8', { fatal: true }).decode(bytes); } catch (e) { return fail(400, 'not UTF-8'); }
  }

  const day = new Date().toISOString().slice(0, 10);   // UTC
  const path = `logs/${device}/${day}/${install.slice(0, 8)}-${name}${kind === 'log' ? '.gz' : '.summary.txt'}`;
  const msg = `log from ${device} ${build}` + (kind === 'log' ? '' : ' summary');
  const err = await putFile(env, path, bytes, msg);
  if (err) return fail(502, err);
  return json(200, { ok: true, path });
}

export default {
  async fetch(request, env) {
    const { pathname } = new URL(request.url);
    try {
      if (pathname === '/v1/health') return request.method === 'GET' ? json(200, { ok: true }) : fail(405, 'method not allowed');
      if (pathname === '/v1/log' || pathname === '/v1/summary') {
        if (request.method !== 'POST') return fail(405, 'method not allowed');
        return await upload(request, env, pathname === '/v1/log' ? 'log' : 'summary');
      }
      return fail(404, 'not found');
    } catch (e) {
      return fail(500, 'internal error');   // no details: nothing from the request or the environment goes back out
    }
  },
};
