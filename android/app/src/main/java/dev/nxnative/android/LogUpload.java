package dev.nxnative.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.Comparator;
import java.util.Date;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Pattern;
import java.util.zip.GZIPOutputStream;

import javax.net.ssl.HttpsURLConnection;

/**
 * Opt-in upload of the game's run logs (LogProvider.dir: &lt;external files&gt;/logs/&lt;title ID&gt;-&lt;time&gt;.log) to a GitHub repository the player names, for
 * debugging and performance work (Settings › Updates › Admin panel, AdminActivity). Off by default. When Home comes to the front (MainActivity.onResume: a game run has
 * ended, normally or not) and it is on, a token is set, no game runs and (by default) the phone is on Wi-Fi, the newest logs written since it was turned on that were
 * not sent yet (at most 3 per pass) are gzipped and PUT through the GitHub Contents API to logs/&lt;device&gt;/&lt;log name&gt;.gz, with a small &lt;log name&gt;.summary.txt
 * beside it (build tag, device, the [vk] fps / pace lines and the digest). Everything runs on a thread of its own with timeouts; the UI and the game never wait for it.
 * <p>
 * The token lives in a file under the app's no-backup folder (getNoBackupFilesDir: private to this app, left out of cloud backups and device transfers), never in the
 * code, the logs or the settings file; it is only sent to api.github.com in the Authorization header.
 */
final class LogUpload {
    private LogUpload() {}

    private static final String TAG = "nxlogupload";
    static final String DEFAULT_REPO = "Zeno-necro/abx-logs";
    private static final Pattern REPO = Pattern.compile("[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+");
    private static final int PER_PASS = 3, KEEP_NAMES = 200;
    private static final long RETRY_MS = 10L * 60 * 1000;   // after a failed automatic pass, Home's resumes do not try again for 10 min (a refused token is not retried on every resume)
    private static final long MAX_RAW = 48L << 20, HEAD_RAW = 4L << 20;   // a longer log is sent as its first 4 MB and its last 44 MB
    private static final long MAX_GZ = 20L << 20;   // a larger gzip is not sent (it grows by a third once base64d in the JSON body; GitHub refuses very large API bodies)
    private static final Handler UI = new Handler(Looper.getMainLooper());
    private static final AtomicBoolean busy = new AtomicBoolean();

    /** Told on the main thread when a pass ends (the admin panel's status line) */
    interface Listener { void done(String status); }
    private static volatile Listener listener;
    static void listen(Listener l) { listener = l; }

    // ---- Settings ----

    private static SharedPreferences prefs(Context c) { return Prefs.open(c, "log_upload"); }

    static boolean enabled(Context c) { return prefs(c).getBoolean("enabled", false); }
    static void enabled(Context c, boolean on) {
        SharedPreferences.Editor e = prefs(c).edit().putBoolean("enabled", on).remove("failed_at");
        if (on && !enabled(c)) e.putLong("enabled_at", System.currentTimeMillis());   // only logs written from now on go automatically ("Send last log now" sends an older one)
        e.commit();
    }

    static boolean wifiOnly(Context c) { return prefs(c).getBoolean("wifi_only", true); }
    static void wifiOnly(Context c, boolean on) { prefs(c).edit().putBoolean("wifi_only", on).commit(); }

    static String repo(Context c) {
        String r = prefs(c).getString("repo", DEFAULT_REPO);
        return r != null && REPO.matcher(r).matches() ? r : DEFAULT_REPO;
    }

    /** Sets the log repository (owner/name); empty or malformed goes back to the default. Returns the one now in use */
    static String repo(Context c, String r) {
        String v = r == null ? "" : r.trim();
        SharedPreferences.Editor e = prefs(c).edit();
        if (v.isEmpty() || !REPO.matcher(v).matches()) e.remove("repo"); else e.putString("repo", v);
        e.commit();
        return repo(c);
    }

    static String status(Context c) { return prefs(c).getString("status", ""); }
    private static void status(Context c, String s) {
        String line = new SimpleDateFormat("MMM d HH:mm", Locale.ROOT).format(new Date()) + " · " + s;
        prefs(c).edit().putString("status", line).commit();
        Log.i(TAG, s);
        UI.post(() -> { Listener l = listener; if (l != null) l.done(line); });
    }

    private static File tokenFile(Context c) { return new File(c.getNoBackupFilesDir(), "log_upload_token"); }

    static boolean hasToken(Context c) { return !token(c).isEmpty(); }

    private static String token(Context c) {
        File f = tokenFile(c);
        if (!f.isFile()) return "";
        try { return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8).trim(); }
        catch (IOException e) { return ""; }
    }

    /** Stores the token (trimmed; empty clears it). False when it could not be written */
    static boolean token(Context c, String t) {
        String v = t == null ? "" : t.trim();
        File f = tokenFile(c);
        prefs(c).edit().remove("failed_at").commit();   // a new token is tried at the next resume
        if (v.isEmpty()) { f.delete(); return true; }
        if (!v.matches("[A-Za-z0-9_]{20,255}")) return false;   // GitHub tokens (ghp_…, github_pat_…): letters, digits and _
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(v.getBytes(StandardCharsets.UTF_8)); return true; }
        catch (IOException e) { f.delete(); return false; }
    }

    private static Set<String> sent(Context c) { return new HashSet<>(prefs(c).getStringSet("sent", new HashSet<>())); }

    private static void markSent(Context c, String name) {
        Set<String> s = sent(c);
        s.add(name);
        if (s.size() > KEEP_NAMES) {   // forget the oldest names (log names start with the title ID and end with the time: the time sorts them within a game)
            List<String> l = new ArrayList<>(s);
            l.sort(Comparator.comparing(LogUpload::timePart));
            s = new HashSet<>(l.subList(l.size() - KEEP_NAMES, l.size()));
        }
        prefs(c).edit().putStringSet("sent", s).commit();
    }

    private static String timePart(String n) { int i = n.indexOf('-'); return i < 0 ? n : n.substring(i + 1); }

    // ---- When ----

    /** MainActivity.onResume: a game run may have ended; sends what is due in the background (silent when off) */
    static void onHome(Context ctx) {
        Context c = ctx.getApplicationContext();
        if (!enabled(c) || !hasToken(c)) return;
        long failed = prefs(c).getLong("failed_at", 0), now = System.currentTimeMillis();
        if (failed > 0 && failed <= now && now - failed < RETRY_MS) return;
        start(c, false);
    }

    /** The admin panel's "Send last log now": the newest log, sent or not, on any network */
    static void sendLastNow(Context ctx) { start(ctx.getApplicationContext(), true); }

    private static void start(Context c, boolean manual) {
        if (!busy.compareAndSet(false, true)) { if (manual) status(c, "An upload is already running"); return; }
        new Thread(() -> {
            try { pass(c, manual); }
            catch (Throwable e) {
                failed(c);
                status(c, "Upload failed: " + e.getClass().getSimpleName() + (e.getMessage() != null ? ": " + e.getMessage() : "") + " (check the connection)");
            }
            finally { busy.set(false); }
        }, "nx-log-upload").start();
    }

    private static void pass(Context c, boolean manual) throws IOException {
        if (!hasToken(c)) { status(c, "No GitHub token set: add one in the admin panel"); return; }
        if (!manual) {   // Home shows as the game's process ends: give it up to 30 s to go before its log is read
            for (int i = 0; i < 6 && ForkUpdater.gameRunning(c); i++) {
                try { Thread.sleep(5000); } catch (InterruptedException e) { Thread.currentThread().interrupt(); return; }
            }
        }
        if (ForkUpdater.gameRunning(c)) { if (manual) status(c, "A game is running: its log is still being written. Stop it first."); return; }
        if (!manual && wifiOnly(c) && !onWifi(c)) { Log.i(TAG, "not on Wi-Fi: logs wait"); return; }
        File[] all = LogProvider.dir(c).listFiles((d, n) -> n.endsWith(".log"));
        if (all == null || all.length == 0) { if (manual) status(c, "No game log yet"); return; }
        Arrays.sort(all, (x, y) -> Long.compare(y.lastModified(), x.lastModified()));   // newest first
        List<File> due = new ArrayList<>();
        if (manual) due.add(all[0]);
        else {
            Set<String> done = sent(c);
            long since = prefs(c).getLong("enabled_at", 0);
            for (File f : all) {
                if (due.size() >= PER_PASS) break;
                if (f.lastModified() < since || done.contains(f.getName()) || f.length() == 0) continue;
                due.add(f);
            }
        }
        if (due.isEmpty()) return;
        int ok = 0;
        for (File f : due) {
            String r = send(c, f);
            if (r != null) { failed(c); status(c, "Not sent: " + f.getName() + " — " + r); return; }
            markSent(c, f.getName());
            ok++;
        }
        prefs(c).edit().remove("failed_at").commit();
        status(c, "Sent " + ok + (ok == 1 ? " log" : " logs") + " to " + repo(c) + " (last: " + due.get(due.size() - 1).getName() + ")");
    }

    private static void failed(Context c) { prefs(c).edit().putLong("failed_at", System.currentTimeMillis()).commit(); }

    /** On Wi-Fi or Ethernet (ACCESS_NETWORK_STATE); unknown counts as not */
    static boolean onWifi(Context c) {
        try {
            ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
            Network n = cm == null ? null : cm.getActiveNetwork();
            NetworkCapabilities nc = n == null ? null : cm.getNetworkCapabilities(n);
            return nc != null && (nc.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || nc.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET));
        } catch (RuntimeException e) { return false; }
    }

    // ---- What ----

    static String device() { return safe(Build.MANUFACTURER + "-" + Build.MODEL, 64); }

    private static String safe(String s, int max) {
        String v = String.valueOf(s).replaceAll("[^A-Za-z0-9._-]", "_");
        return v.length() > max ? v.substring(0, max) : v;
    }

    /** Gzips the log (its first 4 MB and last 44 MB when it is longer than 48 MB) into the cache */
    private static File gzip(Context c, File log) throws IOException {
        File d = new File(c.getCacheDir(), "logupload");
        File[] old = d.listFiles();
        if (old != null) for (File o : old) o.delete();
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("cannot make " + d);
        File gz = new File(d, safe(log.getName(), 120) + ".gz");
        long len = log.length();
        try (RandomAccessFile in = new RandomAccessFile(log, "r"); GZIPOutputStream out = new GZIPOutputStream(new FileOutputStream(gz), 1 << 16)) {
            byte[] b = new byte[1 << 16];
            if (len <= MAX_RAW) copy(in, out, b, len);
            else {
                copy(in, out, b, HEAD_RAW);
                out.write(("\n[log upload] … " + (len - MAX_RAW) + " bytes left out …\n").getBytes(StandardCharsets.UTF_8));
                in.seek(len - (MAX_RAW - HEAD_RAW));
                copy(in, out, b, MAX_RAW - HEAD_RAW);
            }
        }
        return gz;
    }

    private static void copy(RandomAccessFile in, OutputStream out, byte[] b, long n) throws IOException {
        while (n > 0) {
            int k = in.read(b, 0, (int) Math.min(b.length, n));
            if (k <= 0) break;
            out.write(b, 0, k);
            n -= k;
        }
    }

    /** The summary beside the log: build, device, the [vk] fps and pace lines (at most 400) and the digest when ExitWatch made one */
    static String summary(Context c, File log) {
        StringBuilder s = new StringBuilder();
        s.append("log ").append(log.getName()).append(" (").append(log.length()).append(" bytes)\n");
        s.append("build ").append(Prefs.buildTag(c)).append(" · commit ").append(BuildConfig.NX_COMMIT).append(" (").append(BuildConfig.NX_BRANCH).append(") · minSdk ")
                .append(BuildConfig.NX_MIN_SDK).append("\n");
        s.append("device ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL).append(" (").append(Build.SOC_MANUFACTURER).append(' ').append(Build.SOC_MODEL)
                .append("), Android ").append(Build.VERSION.RELEASE).append(" (SDK ").append(Build.VERSION.SDK_INT).append(")\n\n");
        int lines = 0;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(log), StandardCharsets.UTF_8))) {
            String l;
            while ((l = r.readLine()) != null && lines < 400) {
                if (l.length() > 4000) continue;   // the [vk] pace cost line is long
                if (l.contains("[vk] fps") || l.contains("[vk] pace") || (l.contains("[vk]") && l.contains("pace")) || l.contains("build tag") || l.startsWith("device ")) {
                    s.append(l).append('\n');
                    lines++;
                }
            }
        } catch (IOException e) { s.append("(the log could not be read: ").append(e.getMessage()).append(")\n"); }
        File dg = ExitWatch.digestOf(log);
        if (dg.isFile() && dg.length() < (64 << 10)) {
            try { s.append("\n---- digest ----\n").append(new String(Files.readAllBytes(dg.toPath()), StandardCharsets.UTF_8)); }
            catch (IOException ignored) { /* no digest */ }
        }
        return s.toString();
    }

    // ---- How ----

    /** Sends one log and its summary; null when done (or already there), else why not in words */
    private static String send(Context c, File log) throws IOException {
        String repo = repo(c), tok = token(c);
        if (tok.isEmpty()) return "no GitHub token set";
        String base = "logs/" + device() + "/" + safe(log.getName(), 120);
        File gz = gzip(c, log);
        try {
            if (gz.length() > MAX_GZ) return "the gzipped log is " + (gz.length() >> 20) + " MB, over the " + (MAX_GZ >> 20) + " MB limit";
            String msg = "Log " + log.getName() + " from " + device() + " (" + BuildConfig.NX_COMMIT + ")";
            String r;
            try (InputStream in = new FileInputStream(gz)) { r = put(repo, tok, base + ".gz", msg, in, gz.length()); }
            if (r != null) return r;
            byte[] sum = summary(c, log).getBytes(StandardCharsets.UTF_8);
            try (InputStream in = new java.io.ByteArrayInputStream(sum)) { r = put(repo, tok, base + ".summary.txt", msg + " summary", in, sum.length); }
            if (r != null) Log.w(TAG, "summary of " + log.getName() + " not sent: " + r);   // the log itself is there
            return null;
        } finally { gz.delete(); }
    }

    /** A write-through stream whose close only flushes: the Base64 wrapper is closed (its padding written) with the request's stream left open */
    private static final class KeepOpen extends FilterOutputStream {
        KeepOpen(OutputStream o) { super(o); }
        @Override public void write(byte[] b, int off, int len) throws IOException { out.write(b, off, len); }
        @Override public void close() throws IOException { out.flush(); }
    }

    /** PUT /repos/{repo}/contents/{path} with the bytes base64'd as the JSON body streams out; null when created (or already there), else why not */
    private static String put(String repo, String token, String path, String message, InputStream data, long size) throws IOException {
        byte[] head = ("{\"message\":\"" + jsonEscape(message) + "\",\"content\":\"").getBytes(StandardCharsets.UTF_8);
        byte[] tail = "\"}".getBytes(StandardCharsets.UTF_8);
        long b64 = 4 * ((size + 2) / 3);
        HttpsURLConnection conn = (HttpsURLConnection) new URL("https://api.github.com/repos/" + repo + "/contents/" + path).openConnection();
        try {
            conn.setRequestMethod("PUT");
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(15000);
            conn.setReadTimeout(90000);
            conn.setDoOutput(true);
            conn.setFixedLengthStreamingMode(head.length + b64 + tail.length);
            conn.setRequestProperty("Authorization", "Bearer " + token);
            conn.setRequestProperty("Accept", "application/vnd.github+json");
            conn.setRequestProperty("X-GitHub-Api-Version", "2022-11-28");
            conn.setRequestProperty("User-Agent", "BananaNative-logupload");
            conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            try (OutputStream out = conn.getOutputStream()) {
                out.write(head);
                try (OutputStream enc = Base64.getEncoder().wrap(new KeepOpen(out))) {
                    byte[] b = new byte[3 << 14];
                    int k;
                    while ((k = data.read(b)) > 0) enc.write(b, 0, k);
                }
                out.write(tail);
            }
            int code = conn.getResponseCode();
            if (code == 200 || code == 201) return null;
            String gh = errorMessage(conn);
            if (code == 422 && gh.toLowerCase(Locale.ROOT).contains("sha")) return null;   // a file of that name is there already: sent before
            return why(code, repo, gh);
        } finally { conn.disconnect(); }
    }

    private static String errorMessage(HttpsURLConnection conn) {
        try (InputStream e = conn.getErrorStream()) {
            if (e == null) return "";
            Object o = Json.parse(new String(Streams.readUpTo(e, 8 << 10), StandardCharsets.UTF_8));
            String m = o instanceof Map ? Json.str((Map<?, ?>) o, "message") : null;
            return m == null ? "" : m;
        } catch (IOException | RuntimeException x) { return ""; }
    }

    static String why(int code, String repo, String gh) {
        String g = gh == null || gh.isEmpty() ? "" : " (GitHub: " + gh + ")";
        switch (code) {
            case 401: return "HTTP 401: the token was refused — it is wrong, expired or revoked. Make a new one" + g;
            case 403: return "HTTP 403: the token may not write to " + repo + " (it needs Contents: Read and write on that repository), or GitHub's rate limit was reached" + g;
            case 404: return "HTTP 404: " + repo + " was not found — check the log repository's name and that the token was given access to it" + g;
            case 409: return "HTTP 409: the repository is empty or busy — add a first commit (a README) to " + repo + g;
            case 413: return "HTTP 413: the log is too large for GitHub" + g;
            case 422: return "HTTP 422: GitHub refused the file" + g;
            default: return "HTTP " + code + g;
        }
    }

    static String jsonEscape(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char ch = s.charAt(i);
            if (ch == '"' || ch == '\\') b.append('\\').append(ch);
            else if (ch < 0x20) b.append(String.format(Locale.ROOT, "\\u%04x", (int) ch));
            else b.append(ch);
        }
        return b.toString();
    }
}
