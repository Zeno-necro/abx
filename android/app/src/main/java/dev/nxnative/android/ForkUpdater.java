package dev.nxnative.android;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.content.pm.SigningInfo;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.Log;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.time.Instant;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

import javax.net.ssl.HttpsURLConnection;

/**
 * The test app's in-app updater (this fork's GitHub test builds, not the release app's Updater flow). Its APKs carry no release version, so a build is told
 * apart by its commit: the newest non-draft release of the update repository (default Zeno-necro/abx; .github/workflows/release.yml publishes every tag as a
 * pre-release, which GitHub's /releases/latest skips, so the list is read) carries build-info.txt (commit=&lt;full sha&gt;, build-apk.yml) and SHA256SUMS. A
 * release whose commit differs from BuildConfig.NX_COMMIT is offered (Update / Later / Skip this version). The APK that matches this build is taken
 * (BuildConfig.NX_MIN_SDK 31: banana-native-android12-api31-test.apk, else banana-native-api33-test.apk), downloaded to the cache's update/ folder, checked
 * against SHA256SUMS, and its signing certificate compared with the installed app's before Updater.install hands it to PackageInstaller. A different signer is
 * never installed: Android would require an uninstall, which deletes the saves under Android/data; the release page is offered instead.
 * <p>
 * Home's start checks at most once per 6 h (background thread, silent on failure); Settings › Updates › "Check test builds now" checks at once. Nothing is
 * downloaded or installed while a game runs (the :game process).
 */
final class ForkUpdater {
    private ForkUpdater() {}

    private static final String TAG = "nxforkupdate";
    static final String DEFAULT_REPO = "Zeno-necro/abx";
    static final String ASSET_API33 = "banana-native-api33-test.apk", ASSET_API31 = "banana-native-android12-api31-test.apk";
    private static final long INTERVAL_MS = 6L * 60 * 60 * 1000;
    private static final long MAX_APK = 1L << 30, MAX_SMALL = 64 << 10, MAX_LIST = 4 << 20;
    private static final Pattern REPO = Pattern.compile("[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+");
    private static final Pattern HEX64 = Pattern.compile("[0-9a-fA-F]{64}");
    private static final Handler UI = new Handler(Looper.getMainLooper());
    private static boolean checkedThisStart;
    private static volatile boolean busy;   // a check or download runs: no second one

    /** Whether this app uses the commit-based updater: the test app only (the release app has Updater's versioned flow) */
    static boolean enabled() { return !BuildConfig.NX_LIVE; }

    // ---- Settings (the launcher's preferences file) ----

    static boolean autoCheck(Context c) { return Prefs.of(c).getBoolean("fork_update_check", true); }
    static void autoCheck(Context c, boolean on) { Prefs.of(c).edit().putBoolean("fork_update_check", on).commit(); }

    static String repo(Context c) {
        String r = Prefs.of(c).getString("fork_update_repo", DEFAULT_REPO);
        return r != null && REPO.matcher(r).matches() ? r : DEFAULT_REPO;
    }

    /** Sets the update repository (owner/name); an empty or malformed value goes back to the default. Returns the repository now in use */
    static String repo(Context c, String r) {
        String v = r == null ? "" : r.trim();
        SharedPreferences.Editor e = Prefs.of(c).edit();
        if (v.isEmpty() || !REPO.matcher(v).matches()) e.remove("fork_update_repo"); else e.putString("fork_update_repo", v);
        e.commit();
        return repo(c);
    }

    private static String skipped(Context c) { return Prefs.of(c).getString("fork_update_skip", ""); }
    private static void skip(Context c, String commit) { Prefs.of(c).edit().putString("fork_update_skip", commit).commit(); }

    // ---- Pure decisions ----

    /** The release asset this build takes: the Android 12 (minSdk 31) APK for a minSdk 31/32 build, else the API 33 one */
    static String assetName() { return BuildConfig.NX_MIN_SDK < 33 ? ASSET_API31 : ASSET_API33; }

    /** build-info.txt's commit= value (lower case), or null */
    static String commitOf(String buildInfo) {
        if (buildInfo == null) return null;
        for (String l : buildInfo.split("\n")) {
            String t = l.trim();
            if (t.startsWith("commit=")) {
                String v = t.substring(7).trim().toLowerCase(Locale.ROOT);
                return v.matches("[0-9a-f]{7,64}") ? v : null;
            }
        }
        return null;
    }

    /** SHA256SUMS (sha256sum's "&lt;hex&gt;  &lt;name&gt;" or "&lt;hex&gt; *&lt;name&gt;" lines): the lower-case hex for name, or null */
    static String sumOf(String sums, String name) {
        if (sums == null) return null;
        for (String l : sums.split("\n")) {
            String t = l.trim();
            int sp = t.indexOf(' ');
            if (sp != 64) continue;
            String hex = t.substring(0, 64), file = t.substring(sp).trim();
            if (file.startsWith("*")) file = file.substring(1);
            if (file.equals(name) && HEX64.matcher(hex).matches()) return hex.toLowerCase(Locale.ROOT);
        }
        return null;
    }

    /** Whether the release's commit is this build's: the 12-digit NX_COMMIT is a prefix of the full sha (an unknown local commit never matches) */
    static boolean sameCommit(String local, String remote) {
        if (local == null || remote == null) return false;
        String l = local.trim().toLowerCase(Locale.ROOT);
        return l.length() >= 7 && l.matches("[0-9a-f]+") && remote.toLowerCase(Locale.ROOT).startsWith(l);
    }

    // ---- The release ----

    static final class Release {
        String tag, name, body, page, published, commit, sha256, apkUrl, apkName;
        long apkSize;
        /** published before this app was installed or last updated: possibly an older build than the one running */
        boolean maybeOlder;
    }

    private static final class Failure extends IOException { Failure(String m) { super(m); } }

    private static HttpsURLConnection open(String url, String accept, int connectMs, int readMs) throws IOException {
        URL u = new URL(url);
        if (!"https".equals(u.getProtocol())) throw new Failure("not an https link: " + url);
        HttpsURLConnection c = (HttpsURLConnection) u.openConnection();
        c.setRequestProperty("User-Agent", "BananaNative-updater");
        c.setRequestProperty("Accept", accept);
        c.setConnectTimeout(connectMs);
        c.setReadTimeout(readMs);
        c.setInstanceFollowRedirects(true);   // release assets redirect from github.com to its object storage (https to https)
        int code = c.getResponseCode();
        if (code == 403 || code == 429) { c.disconnect(); throw new Failure("GitHub's rate limit was reached; try again later"); }
        if (code != 200) { c.disconnect(); throw new Failure("GitHub answered HTTP " + code + " for " + url); }
        if (!okHost(c.getURL().getHost())) { c.disconnect(); throw new Failure("the download was redirected to an unexpected host: " + c.getURL().getHost()); }
        return c;
    }

    private static boolean okHost(String h) {
        if (h == null) return false;
        String l = h.toLowerCase(Locale.ROOT);
        return l.equals("github.com") || l.equals("api.github.com") || l.endsWith(".githubusercontent.com");
    }

    private static String getText(String url, String accept, long max) throws IOException {
        HttpsURLConnection c = open(url, accept, 8000, 15000);
        try (InputStream in = c.getInputStream()) {
            byte[] b = Streams.readUpTo(in, (int) max + 1);
            if (b.length > max) throw new Failure("the answer from " + url + " is too large");
            return new String(b, StandardCharsets.UTF_8);
        } finally { c.disconnect(); }
    }

    /** The newest non-draft release of repo with its build-info commit and this build's APK and checksum (network: call off the UI thread) */
    static Release fetchRelease(Context c, String repo) throws IOException {
        String json = getText("https://api.github.com/repos/" + repo + "/releases?per_page=5", "application/vnd.github+json", MAX_LIST);
        Object root;
        try { root = Json.parse(json); } catch (RuntimeException e) { throw new Failure("GitHub's answer could not be read: " + e.getMessage()); }
        if (!(root instanceof List)) throw new Failure("GitHub's answer is not a list of releases");
        Map<?, ?> rel = null;
        for (Object o : (List<?>) root) if (o instanceof Map && !Json.bool((Map<?, ?>) o, "draft")) { rel = (Map<?, ?>) o; break; }
        if (rel == null) throw new Failure(repo + " has no published release");
        Release r = new Release();
        r.tag = String.valueOf(Json.str(rel, "tag_name"));
        r.name = Json.str(rel, "name");
        r.body = Json.str(rel, "body");
        r.page = Json.str(rel, "html_url");
        if (r.page == null || !r.page.startsWith("https://github.com/")) r.page = "https://github.com/" + repo + "/releases";
        r.published = Json.str(rel, "published_at");
        String infoUrl = null, sumsUrl = null;
        Object as = rel.get("assets");
        if (as instanceof List) for (Object x : (List<?>) as) {
            if (!(x instanceof Map)) continue;
            Map<?, ?> a = (Map<?, ?>) x;
            String n = Json.str(a, "name"), u = Json.str(a, "browser_download_url");
            if (n == null || u == null || !u.startsWith("https://github.com/")) continue;
            if (n.equals("build-info.txt")) infoUrl = u;
            else if (n.equals("SHA256SUMS")) sumsUrl = u;
            else if (n.equals(assetName())) { r.apkUrl = u; r.apkName = n; r.apkSize = Json.num(a, "size"); }
        }
        if (r.apkUrl == null) throw new Failure(r.tag + " has no " + assetName());
        if (infoUrl == null) throw new Failure(r.tag + " has no build-info.txt, so its commit is unknown");
        r.commit = commitOf(getText(infoUrl, "application/octet-stream", MAX_SMALL));
        if (r.commit == null) throw new Failure(r.tag + "'s build-info.txt names no commit");
        if (sumsUrl != null) r.sha256 = sumOf(getText(sumsUrl, "application/octet-stream", MAX_SMALL), r.apkName);
        r.maybeOlder = publishedBeforeInstall(c, r.published);
        return r;
    }

    @SuppressWarnings("deprecation")   // getPackageInfo(String, int): the PackageInfoFlags overload is API 33
    private static boolean publishedBeforeInstall(Context c, String published) {
        if (published == null) return false;
        try {
            long when = Instant.parse(published).toEpochMilli();
            PackageInfo me = c.getPackageManager().getPackageInfo(c.getPackageName(), 0);
            return when < me.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException | RuntimeException e) { return false; }
    }

    // ---- Is a game running ----

    /** The game's process (:game) runs: nothing is downloaded or installed meanwhile */
    static boolean gameRunning(Context c) {
        ActivityManager am = c.getSystemService(ActivityManager.class);
        List<ActivityManager.RunningAppProcessInfo> l = am == null ? null : am.getRunningAppProcesses();
        if (l != null) for (ActivityManager.RunningAppProcessInfo p : l) if (p.processName != null && p.processName.endsWith(":game")) return true;
        return false;
    }

    // ---- The checks ----

    private static boolean gone(Activity a) { return a.isFinishing() || a.isDestroyed(); }

    /** Home's start (MainActivity.onCreate): at most once per process and once per 6 h, in the background; a newer build opens the offer, a failure is a log line */
    static void onStart(Activity a) {
        if (!enabled() || checkedThisStart) return;
        checkedThisStart = true;
        Context app = a.getApplicationContext();
        if (!autoCheck(app)) return;
        long now = System.currentTimeMillis(), last = Prefs.of(app).getLong("fork_update_last", 0);
        if (last > 0 && last <= now && now - last < INTERVAL_MS) return;
        if (busy) return;
        busy = true;
        new Thread(() -> {
            try {
                if (gameRunning(app)) { Log.i(TAG, "check skipped: a game is running"); return; }
                Release r;
                try { r = fetchRelease(app, repo(app)); }
                catch (Throwable e) { Log.w(TAG, "update check failed: " + e.getMessage()); return; }
                Prefs.of(app).edit().putLong("fork_update_last", System.currentTimeMillis()).commit();
                if (sameCommit(BuildConfig.NX_COMMIT, r.commit)) { Log.i(TAG, "up to date (" + BuildConfig.NX_COMMIT + ")"); return; }
                if (r.commit.equals(skipped(app))) { Log.i(TAG, r.tag + " (" + r.commit + ") was skipped by the player"); return; }
                if (r.maybeOlder) { Log.i(TAG, r.tag + " was published before this app was installed: not offered at start"); return; }
                Log.i(TAG, r.tag + " (" + r.commit + ") differs from " + BuildConfig.NX_COMMIT);
                final Release got = r;
                UI.post(() -> { if (!gone(a)) offer(a, got); });
            } finally { busy = false; }
        }, "nx-fork-update-check").start();
    }

    /** Settings › Updates › Check test builds now: the offer, or why there is none */
    static void checkNow(Activity a) {
        if (busy) { Toast.makeText(a, "An update check or download is already running", Toast.LENGTH_SHORT).show(); return; }
        if (gameRunning(a)) { info(a, "A game is running. Stop it before updating."); return; }
        busy = true;
        AlertDialog wait = new PadFocus.Builder(a).setMessage("Checking " + repo(a) + " for a newer build…").setCancelable(false).create();
        wait.show();
        Context app = a.getApplicationContext();
        new Thread(() -> {
            Release r = null; String err = null;
            try { r = fetchRelease(app, repo(app)); Prefs.of(app).edit().putLong("fork_update_last", System.currentTimeMillis()).commit(); }
            catch (Throwable e) { err = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName(); Log.w(TAG, "update check failed: " + err); }
            final Release got = r; final String fail = err;
            UI.post(() -> {
                busy = false;
                if (gone(a)) return;
                wait.dismiss();
                if (fail != null) info(a, "Update check failed: " + fail);
                else if (sameCommit(BuildConfig.NX_COMMIT, got.commit)) Toast.makeText(a, "Up to date: " + got.tag + " is this build (" + BuildConfig.NX_COMMIT + ")", Toast.LENGTH_LONG).show();
                else offer(a, got);
            });
        }, "nx-fork-update-check").start();
    }

    private static void info(Activity a, String msg) { new PadFocus.Builder(a).setTitle("Updates").setMessage(msg).setPositiveButton(android.R.string.ok, null).show(); }

    private static String excerpt(String body) {
        if (body == null) return "";
        String b = body.replace("\r", "").trim();
        return b.length() > 700 ? b.substring(0, 700).trim() + "…" : b;
    }

    /** The offer: tag, commit, size, the notes' start; Update, Later, Skip this version */
    static void offer(Activity a, Release r) {
        StringBuilder m = new StringBuilder();
        m.append(r.name != null && !r.name.isEmpty() ? r.name : r.tag).append("\n");
        m.append("Release ").append(r.tag).append(" · commit ").append(r.commit.length() > 12 ? r.commit.substring(0, 12) : r.commit).append("\n");
        m.append("This build: ").append(BuildConfig.NX_COMMIT).append(" (").append(BuildConfig.NX_BRANCH).append(")\n");
        m.append(r.apkName).append(" · ").append(UpdateCheck.mb(r.apkSize)).append("\n");
        if (r.published != null) m.append("Published ").append(r.published).append("\n");
        if (r.maybeOlder) m.append("\nThis release was published before this app was installed: it may be an older build than the one you have.\n");
        if (r.sha256 == null) m.append("\nThe release has no SHA-256 checksum for this APK: it cannot be installed from here.\n");
        String notes = excerpt(r.body);
        if (!notes.isEmpty()) m.append("\n").append(notes);
        String text = m.toString();
        new PadFocus.Builder(a).setTitle("Update available")
                .setMessage(text)
                .setPositiveButton("Update", (d, w) -> download(a, r))
                .setNeutralButton("Skip this version", (d, w) -> skip(a, r.commit))
                .setNegativeButton("Later", null)
                .show();
    }

    // ---- Download, check, install ----

    private static File dir(Context c) { return new File(c.getCacheDir(), "update"); }

    private static void download(Activity a, Release r) {
        if (gameRunning(a)) { info(a, "A game is running. Stop it before updating."); return; }
        if (r.sha256 == null) { info(a, "The release has no SHA-256 checksum for " + r.apkName + " in SHA256SUMS, so the download cannot be verified. Open the release page instead."); return; }
        if (busy) return;
        busy = true;
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView st = Ui.body(a, "Starting…");
        box.addView(st);
        ProgressBar bar = Ui.progress(a);
        bar.setMax(1000);
        Ui.add(box, bar, 12);
        final boolean[] cancel = {false};
        AlertDialog d = Ui.sheet(a, "Downloading " + r.tag, box).setCancelable(false).setNegativeButton("Cancel", (x, w) -> cancel[0] = true).show();
        Context app = a.getApplicationContext();
        new Thread(() -> {
            File f = null; String err = null; int check = SIGNER_UNKNOWN;
            try {
                f = fetch(app, r, cancel, (n, total) -> UI.post(() -> {
                    bar.setProgress(total > 0 ? (int) Math.min(1000, n * 1000 / total) : 0);
                    st.setText(UpdateCheck.mb(n) + " / " + UpdateCheck.mb(total));
                }));
                check = signer(app, f);
            } catch (Throwable e) { if (f != null) f.delete(); err = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName(); Log.w(TAG, "download of " + r.apkUrl + " failed: " + err); }
            final File got = f; final String fail = err; final int sig = check;
            UI.post(() -> {
                busy = false;
                if (d.isShowing()) d.dismiss();
                if (cancel[0] || gone(a)) { if (got != null) got.delete(); return; }
                if (fail != null) { info(a, "Update not installed: " + fail); return; }
                installChecked(a, r, got, sig);
            });
        }, "nx-fork-update-download").start();
    }

    interface Progress { void at(long n, long total); }

    /** Downloads the APK into cache/update/ and checks its size and its SHA-256 against SHA256SUMS; only a checked file is returned */
    static File fetch(Context c, Release r, boolean[] cancel, Progress p) throws IOException {
        if (r.apkSize > MAX_APK) throw new Failure("the APK is larger than 1 GB");
        File d = dir(c);
        File[] old = d.listFiles();
        if (old != null) for (File o : old) o.delete();
        if (!d.isDirectory() && !d.mkdirs()) throw new Failure("cannot make " + d);
        File part = new File(d, r.apkName + ".part"), apk = new File(d, r.apkName);
        MessageDigest md;
        try { md = MessageDigest.getInstance("SHA-256"); } catch (NoSuchAlgorithmException e) { throw new Failure("no SHA-256"); }
        long n = 0, size = r.apkSize;
        HttpsURLConnection conn = open(r.apkUrl, "application/octet-stream", 15000, 30000);
        try (InputStream in = conn.getInputStream(); OutputStream out = new FileOutputStream(part)) {
            byte[] b = new byte[1 << 16]; int k; long shown = 0;
            while ((k = in.read(b)) > 0) {
                if (cancel[0]) throw new Failure("cancelled");
                if ((n += k) > MAX_APK || (size > 0 && n > size)) throw new Failure("the download is larger than the release says");
                out.write(b, 0, k);
                md.update(b, 0, k);
                if (n - shown >= (256 << 10)) { shown = n; p.at(n, size); }
            }
        } catch (IOException e) { part.delete(); throw e; }
        finally { conn.disconnect(); }
        p.at(n, size);
        if (size > 0 && n != size) { part.delete(); throw new Failure("the download is incomplete (" + n + " of " + size + " bytes)"); }
        StringBuilder h = new StringBuilder();
        for (byte x : md.digest()) h.append(String.format(Locale.ROOT, "%02x", x));
        if (!h.toString().equals(r.sha256)) { part.delete(); throw new Failure("the download's SHA-256 (" + h + ") does not match SHA256SUMS"); }
        Log.i(TAG, r.apkName + ": " + n + " bytes, SHA-256 matches SHA256SUMS");
        if (!part.renameTo(apk)) { part.delete(); throw new Failure("cannot rename the download"); }
        return apk;
    }

    static final int SIGNER_SAME = 0, SIGNER_DIFFERENT = 1, SIGNER_OTHER_APP = 2, SIGNER_UNKNOWN = 3;

    /** Compares the downloaded APK's package and signing certificate with this app's (GET_SIGNING_CERTIFICATES, API 28+) */
    @SuppressWarnings("deprecation")   // the int-flag overloads: PackageInfoFlags is API 33 and this app runs from API 31
    static int signer(Context c, File apk) {
        PackageManager pm = c.getPackageManager();
        PackageInfo got = pm.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNING_CERTIFICATES);
        if (got == null) return SIGNER_UNKNOWN;
        if (!c.getPackageName().equals(got.packageName)) return SIGNER_OTHER_APP;
        PackageInfo me;
        try { me = pm.getPackageInfo(c.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES); }
        catch (PackageManager.NameNotFoundException e) { return SIGNER_UNKNOWN; }
        SigningInfo a = got.signingInfo, b = me.signingInfo;
        if (a == null || b == null) return SIGNER_UNKNOWN;
        Set<String> mine = certs(b.getApkContentsSigners());
        if (mine.isEmpty()) return SIGNER_UNKNOWN;
        if (certs(a.getApkContentsSigners()).equals(mine)) return SIGNER_SAME;
        if (!a.hasMultipleSigners() && !b.hasMultipleSigners() && certs(a.getSigningCertificateHistory()).containsAll(mine)) return SIGNER_SAME;   // a rotated key whose lineage includes ours
        return SIGNER_DIFFERENT;
    }

    private static Set<String> certs(Signature[] s) {
        Set<String> out = new HashSet<>();
        if (s == null) return out;
        for (Signature x : s) if (x != null) out.add(x.toCharsString());
        return out;
    }

    private static void installChecked(Activity a, Release r, File apk, int signer) {
        if (gameRunning(a)) { apk.delete(); info(a, "A game is running. Stop it before updating."); return; }
        if (signer == SIGNER_SAME) {
            Log.i(TAG, r.apkName + ": same signer, installing " + r.tag);
            Updater.install(a, apk);   // "install unknown apps" first when it is off (Updater.resume continues), then the PackageInstaller session and Android's confirmation
            return;
        }
        apk.delete();
        String why = signer == SIGNER_OTHER_APP ? "This APK is a different app (another package name), so it cannot update this one."
                : signer == SIGNER_DIFFERENT ? "This build is signed with a different key than the app you have installed."
                : "The APK's signing certificate could not be read, so it is not installed.";
        String msg = why + "\n\nAndroid only updates an app with an APK signed by the same key. Installing this build would require uninstalling the current app first, "
                + "and uninstalling DELETES its data in Android/data (your saves).\n\nIf you want this build anyway: back up the saves folder first (Android/data/"
                + a.getPackageName() + "/files), then download the APK from the release page in your browser, uninstall, install, and copy the saves back.";
        Log.w(TAG, r.apkName + ": not installed, signer check " + signer);
        new PadFocus.Builder(a).setTitle("Update not installed")
                .setMessage(msg)
                .setPositiveButton("Open release page", (d, w) -> openPage(a, r.page))
                .setNegativeButton("Cancel", null)
                .show();
    }

    private static void openPage(Activity a, String url) {
        try { a.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); }
        catch (ActivityNotFoundException e) { Toast.makeText(a, url, Toast.LENGTH_LONG).show(); }
    }

    // ---- Settings rows (Settings › Updates, the test app) ----

    /** The test app's update rows into card: Check for test builds (switch, 6-hourly at Home's start), Update repository, Check test builds now */
    static void addRows(Activity a, LinearLayout card) {
        if (!enabled()) return;
        card.addView(new Ui.Setting(a, "🛰️", "Check for test builds", null)
                .toggle(a, autoCheck(a), (b, on) -> autoCheck(a, on))
                .value("At Home's start, at most every 6 h: a newer GitHub build of this test app is offered").view);
        Ui.Setting repoRow = new Ui.Setting(a, "📦", "Update repository", null).chevron(a);
        repoRow.value(repo(a));
        repoRow.view.setOnClickListener(v -> {
            EditText field = new EditText(a);
            field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
            field.setSingleLine(true);
            field.setText(repo(a));
            field.setHint(DEFAULT_REPO);
            new PadFocus.Builder(a).setTitle("Update repository (owner/name)").setView(field)
                    .setPositiveButton(android.R.string.ok, (d, w) -> repoRow.value(repo(a, field.getText().toString())))
                    .setNeutralButton("Default", (d, w) -> repoRow.value(repo(a, "")))
                    .setNegativeButton("Cancel", null).show();
        });
        card.addView(repoRow.view);
        card.addView(new Ui.Setting(a, "🔁", "Check test builds now", v -> checkNow(a)).chevron(a)
                .value("This build: " + BuildConfig.NX_COMMIT + " · " + assetName()).view);
    }
}
