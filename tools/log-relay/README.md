# abx-log-relay

A small Cloudflare Worker that receives the launcher's opt-in run logs and commits them to a private GitHub repository. Only the Worker holds the GitHub
token (as a Cloudflare secret), so players need no GitHub account and no token is ever built into the app or kept in this repository.

## Endpoints

| Request | Body | Written to |
| --- | --- | --- |
| `GET /v1/health` | none | answers `{"ok":true}` |
| `POST /v1/log` | the gzipped log (must start with `1f 8b`, at most `MAX_BYTES`, 1 MiB by default) | `logs/<device>/<YYYY-MM-DD>/<install id first 8>-<log name>.gz` |
| `POST /v1/summary` | UTF-8 text, at most 64 KiB | `logs/<device>/<YYYY-MM-DD>/<install id first 8>-<log name>.summary.txt` |

Headers on both POSTs:

- `X-Relay-App: banana-native` (required; anything else gets 403). This is not a secret, it ships in the APK; it only turns away stray traffic.
- `X-Install`: the app's random install id, 8 to 32 hex digits (required).
- `X-Log-Name`: the log's file name, `[A-Za-z0-9._-]`, ending `.log` or `.txt`, at most 100 characters (required).
- `X-Device`: the device model, cut to `[A-Za-z0-9._-]` and 40 characters (optional, default `unknown`).
- `X-Build`: the app build, at most 120 characters (optional).

Answers are JSON: `{"ok":true,"path":"logs/..."}` or `{"ok":false,"error":"..."}` (400 bad request, 403 wrong app header, 413 too large, 429 rate limited,
502 GitHub refused). A 503 with an HTML body comes from Cloudflare itself, usually the CPU limit (see Plan and size cap). The date is UTC. Sending the same log twice is answered `ok` (GitHub already has the file).

Rate limits: 40 requests per hour per client IP and per install id (a log and its summary are two requests, so about 20 uploads). They are counted in
memory per Worker isolate, and also in KV when the optional `RATE` namespace is bound (see `wrangler.toml`), which makes them hold across isolates.

## Plan and size cap

Each log is base64-encoded and wrapped in JSON for GitHub inside the Worker, which costs CPU time: about 125 ms for an 8 MiB log. The Workers Free
plan allows 10 ms of CPU per request, so on Free a log over roughly 300-500 KB is cut off by Cloudflare (error 1102, an HTML page with status 503, which
the app shows as "HTTP 503: the relay is unavailable or went over its CPU limit"). So:

- **Workers Paid plan** (recommended): you can raise `MAX_BYTES` (and `RELAY_MAX_GZ` in LogUpload.java) up to 8 MiB. Optionally uncomment the `[limits]` block in `wrangler.toml`
  (`cpu_ms = 30000`) for headroom.
- **Workers Free plan**: lower `MAX_BYTES` in `wrangler.toml` to about `262144` (256 KiB) and `RELAY_MAX_GZ` in
  `android/app/src/main/java/dev/nxnative/android/LogUpload.java` to the same size, so the app skips larger logs instead of retrying them. Check the
  size with a real log and `npx wrangler tail` (look for "exceeded CPU" errors). Leave the `[limits]` block commented out: a Free plan deploy rejects it.

## Setup

1. Create the log repository on GitHub: **Zeno-necro/abx-logs**, set to **Private**, initialised with a README (the Contents API needs a default branch).
2. Create a fine-grained personal access token (GitHub, Settings, Developer settings, Personal access tokens, Fine-grained tokens, Generate new token):
   - Resource owner: Zeno-necro
   - Repository access: **Only select repositories**, and select **Zeno-necro/abx-logs** only
   - Repository permissions: **Contents: Read and write** (Metadata: Read-only is added by GitHub); nothing else
   - An expiry you will remember to renew; when it expires, uploads fail with `github 401` until step 5 is repeated with a new token
3. Install Node.js 18 or later, then in this folder (`tools/log-relay`) sign in to Cloudflare:

   ```
   npx wrangler login
   ```

4. (Optional) Create the KV namespace for rate limits that hold across isolates: `npx wrangler kv namespace create RATE`, then uncomment the
   `[[kv_namespaces]]` block in `wrangler.toml` and paste the id it printed.
5. Store the token as the Worker's secret (paste it when asked; it is not written to any file):

   ```
   npx wrangler secret put GITHUB_TOKEN
   ```

6. Deploy:

   ```
   npx wrangler deploy
   ```

   It prints the Worker's URL, such as `https://abx-log-relay.<your subdomain>.workers.dev`. Check it with
   `curl https://abx-log-relay.<your subdomain>.workers.dev/v1/health`, which answers `{"ok":true}`.
7. Put that URL (without a path or trailing slash) into the GitHub repository variable **NX_LOG_RELAY** of **Zeno-necro/abx** (Settings, Secrets and
   variables, Actions, Variables tab, New repository variable), so the APK builds bake it in. It is a variable, not a secret: the URL is not
   confidential, the token stays in Cloudflare.

## Changing it

- Another log repository or size cap: edit `LOG_REPO` / `MAX_BYTES` in `wrangler.toml` (a new `MAX_BYTES` also goes into `RELAY_MAX_GZ` in
  `LogUpload.java`, and above about 256 KiB it needs the Paid plan) and run `npx wrangler deploy` again (the token must have
  Contents read and write on the new repository).
- A new token: `npx wrangler secret put GITHUB_TOKEN` again; no redeploy is needed.
- Live errors (status codes only; the Worker never logs bodies or the token): `npx wrangler tail`.
