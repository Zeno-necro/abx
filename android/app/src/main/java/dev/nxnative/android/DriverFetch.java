package dev.nxnative.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import javax.net.ssl.HttpsURLConnection;

/**
 * Driver download (GpuDriver's "Install…" → "Download…"): lists the .zip assets of the public GitHub releases of the repositories below (Alpine's .apk assets: its driver
 * zip is inside, DriverZip.fromApk), newest release first, and, only when the user taps one, downloads it into the cache, installs it through GpuDriver.install and picks it. Nothing is fetched in the background or without a tap (the driver the AYN edition's APK brings: BundledDriver).
 * The repositories' own licences apply to what they publish (android/NOTICE.md).
 */
final class DriverFetch {
    private DriverFetch() {}

    /** The one list of driver repositories: { GitHub owner/name, label } */
    static final String[][] REPOS = {
        {"AlpineBuilds/alpine-releases", "Alpine Turnip for the AYN Thor (Adreno 740)"},
        {"MrPurple666/purple-turnip", "Mr. Purple Turnip"},
        {"K11MCH1/AdrenoToolsDrivers", "KIMCHI Turnip"},
        {"whitebelyash/freedreno_turnip-CI", "whitebelyash Turnip CI"},
        {"Weab-chan/freedreno_turnip-CI", "Weab-chan Freedreno CI"},
        {"crueter/GameHub-8Elite-Drivers", "GameHub Adreno 8xx"},
        {"StevenMXZ/Adreno-Tools-Drivers", "StevenMXZ Qualcomm 891.14 (recommended) and Turnip"},
    };

    /** Alpine publishes its driver only inside its app's APK, and builds it for Android 13: not offered below that */
    static final String IN_APK = "AlpineBuilds/alpine-releases";
    private static List<String[]> repos() {
        List<String[]> out = new ArrayList<>();
        for (String[] r : REPOS) if (!r[0].equals(IN_APK) || Build.VERSION.SDK_INT >= 33) out.add(r);
        return out;
    }

    private static final long MAX_ZIP = 512L << 20;
    private static final Handler UI = new Handler(Looper.getMainLooper());

    static final class Asset {
        final String repo, tag, name, url, digest; final long size; final boolean newest;
        /** digest: GitHub's "sha256:<hex>", or empty; newest: of the repository's newest release with a driver */
        Asset(String repo, String tag, String name, String url, long size, String digest, boolean newest) {
            this.repo = repo; this.tag = tag; this.name = name; this.url = url; this.size = size; this.digest = digest; this.newest = newest;
        }
        boolean recommended() { return repo.equals(GpuDriver.RECOMMENDED_REPO) && tag.equals(GpuDriver.RECOMMENDED_TAG); }
        String label() { return (recommended() ? "(recommended) " : newest ? "(newest) " : "") + tag + "\n  " + name + String.format(Locale.US, "  (%.1f MB)", size / 1048576.0); }
    }

    /** A message for the user, without a stack trace */
    private static final class Failure extends IOException { Failure(String m) { super(m); } }

    private static HttpsURLConnection open(String url, String accept) throws IOException {
        URL u = new URL(url);
        if (!"https".equals(u.getProtocol())) throw new Failure("not an https link: " + url);
        HttpsURLConnection c = (HttpsURLConnection) u.openConnection();
        c.setRequestProperty("User-Agent", "BananaNative-driver-fetch");
        c.setRequestProperty("Accept", accept);
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setInstanceFollowRedirects(true);   // release assets redirect to GitHub's object storage (https to https)
        int code = c.getResponseCode();
        if (code == 403 || code == 429) { c.disconnect(); throw new Failure("GitHub rate limit, try again later"); }
        if (code != 200) { c.disconnect(); throw new Failure("GitHub answered HTTP " + code); }
        return c;
    }

    private static String why(Throwable e) {
        if (e instanceof UnknownHostException || e instanceof ConnectException) return "No network (cannot reach GitHub)";
        if (e instanceof SocketTimeoutException) return "No network (GitHub did not answer in time)";
        if (e instanceof Failure) return e.getMessage();
        if (e instanceof JSONException) return "GitHub's answer could not be read: " + e.getMessage();
        return e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();   // GpuDriver.install's reasons (no meta.json, …)
    }

    /** The driver assets (.zip; Alpine's .apk) of a repository's releases, newest release first (network: call off the UI thread) */
    static List<Asset> list(String repo) throws IOException, JSONException {
        HttpsURLConnection c = open("https://api.github.com/repos/" + repo + "/releases?per_page=30", "application/vnd.github+json");
        String body;
        try (InputStream in = c.getInputStream()) { body = new String(Streams.readAll(in), StandardCharsets.UTF_8); }
        finally { c.disconnect(); }
        List<Asset> out = new ArrayList<>();
        JSONArray rel = new JSONArray(body);
        String ext = repo.equals(IN_APK) ? ".apk" : ".zip", newest = null;
        for (int k = 0; k < rel.length(); k++) {
            JSONObject r = rel.getJSONObject(k);
            if (r.optBoolean("draft")) continue;
            String tag = r.optString("tag_name", r.optString("name", "?"));
            JSONArray as = r.optJSONArray("assets");
            if (as == null) continue;
            for (int j = 0; j < as.length(); j++) {
                JSONObject a = as.getJSONObject(j);
                String n = a.optString("name", ""), url = a.optString("browser_download_url", "");
                if (!n.toLowerCase(Locale.ROOT).endsWith(ext) || !url.startsWith("https://")) continue;
                if (newest == null) newest = tag;
                out.add(new Asset(repo, tag, n, url, a.optLong("size", 0), a.optString("digest", ""), tag.equals(newest)));
            }
        }
        return out;
    }

    interface Progress { void at(int percent); }

    /** Downloads the asset into the cache, checks it against GitHub's SHA-256 when it gives one, installs it and returns the driver (network: call off the UI thread) */
    static GpuDriver.Info fetch(Activity a, Asset as, Progress progress) throws IOException {
        if (as.size > MAX_ZIP) throw new Failure("the zip is larger than 512 MB: not a driver package");
        File tmp = File.createTempFile("driver-", ".zip", a.getCacheDir()), inner = null;
        try {
            MessageDigest sha;
            try { sha = MessageDigest.getInstance("SHA-256"); } catch (NoSuchAlgorithmException e) { throw new IOException(e); }
            HttpsURLConnection c = open(as.url, "application/octet-stream");
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(tmp)) {
                byte[] b = new byte[1 << 16]; long n = 0; int k, shown = -1;
                while ((k = in.read(b)) > 0) { if ((n += k) > MAX_ZIP) throw new Failure("the download is larger than 512 MB: not a driver package"); out.write(b, 0, k); sha.update(b, 0, k);
                    int pc = as.size > 0 ? (int) Math.min(100, n * 100 / as.size) : -1;
                    if (pc != shown) progress.at(shown = pc);
                }
            } finally { c.disconnect(); }
            if (as.digest.startsWith("sha256:")) {
                StringBuilder hex = new StringBuilder();
                for (byte x : sha.digest()) hex.append(String.format(Locale.ROOT, "%02x", x));
                if (!as.digest.substring(7).equalsIgnoreCase(hex.toString())) throw new Failure("the download is damaged, try again");
            }
            File zip = tmp;
            if (as.repo.equals(IN_APK)) { inner = File.createTempFile("driver-", ".zip", a.getCacheDir()); DriverZip.fromApk(tmp, inner); zip = inner; }
            try (InputStream in = new FileInputStream(zip)) { return GpuDriver.install(a, in, as.name.replaceAll("(?i)(\\.adpkg)?\\.(zip|apk)$", "")); }
        } finally { tmp.delete(); if (inner != null) inner.delete(); }
    }

    private static boolean gone(Activity a) { return a.isFinishing() || a.isDestroyed(); }

    private static AlertDialog busy(Activity a, String msg) {
        AlertDialog d = new PadFocus.Builder(a).setMessage(msg).setCancelable(false).create();
        d.show();
        return d;
    }

    /** "Download…": the repositories, then a repository's zips; a tap on a zip downloads, installs and picks it, then reopens the driver dialog (request = its picker's request code) */
    static void dialog(Activity a, int request) {
        List<String[]> repos = repos();
        String[] labels = new String[repos.size()];
        for (int k = 0; k < labels.length; k++) labels[k] = repos.get(k)[1] + "\n  github.com/" + repos.get(k)[0];
        new PadFocus.Builder(a).setTitle(Tx.s(R.string.game_download_a_driver_github_releases))
                .setItems(labels, (d, w) -> releases(a, repos.get(w)[0], request))
                .setNegativeButton(Tx.s(R.string.common_cancel), null).show();
    }

    private static void releases(Activity a, String repo, int request) {
        AlertDialog wait = busy(a, "Reading the releases of " + repo + "…");
        new Thread(() -> {
            List<Asset> l = null; String err = null;
            try { l = list(repo); } catch (Throwable e) { err = why(e); }   // nothing on this thread may end the app
            final List<Asset> got = l; final String fail = err;
            UI.post(() -> {
                if (gone(a)) return;
                wait.dismiss();
                if (fail != null) { Toast.makeText(a, repo + ": " + fail, Toast.LENGTH_LONG).show(); return; }
                if (got.isEmpty()) { Toast.makeText(a, Tx.s(R.string.game_no_zip_assets, repo), Toast.LENGTH_LONG).show(); return; }
                for (int k = 0; k < got.size(); k++) if (got.get(k).recommended()) { got.add(0, got.remove(k)); break; }   // the recommended build first
                String[] labels = new String[got.size()];
                for (int k = 0; k < got.size(); k++) labels[k] = got.get(k).label();
                new PadFocus.Builder(a).setTitle(repo)
                        .setItems(labels, (d, w) -> download(a, got.get(w), request))
                        .setNegativeButton(Tx.s(R.string.common_back), (d, w) -> dialog(a, request)).show();
            });
        }, "driver-list").start();
    }

    private static void download(Activity a, Asset as, int request) {
        AlertDialog wait = busy(a, "Downloading " + as.name + "…");
        new Thread(() -> {
            GpuDriver.Info i = null; String err = null;
            try { i = fetch(a, as, pc -> UI.post(() -> { if (pc >= 0 && !gone(a) && wait.isShowing()) wait.setMessage("Downloading " + as.name + "… " + pc + " %"); })); } catch (Throwable e) { err = why(e); }   // a damaged zip throws unchecked exceptions too (DriverZip turns them into reasons)
            final GpuDriver.Info got = i; final String fail = err;
            if (got != null) GpuDriver.select(a, got);
            UI.post(() -> {
                if (gone(a)) return;
                wait.dismiss();
                if (fail != null) { Toast.makeText(a, Tx.s(R.string.game_not_installed_reason, fail), Toast.LENGTH_LONG).show(); return; }
                Toast.makeText(a, Tx.s(R.string.game_installed_and_picked, got.label()), Toast.LENGTH_LONG).show();
                GpuDriver.dialog(a, request);
            });
        }, "driver-download").start();
    }
}
