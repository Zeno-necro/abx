package dev.nxnative.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

import java.io.InputStream;
import java.util.Map;

/**
 * The GPU driver this APK brings (-PnxBundleDriver: assets/drivers/, android/drivers/alpine-turnip/README.md; none in most builds): installed once per driver, off the UI
 * thread, on the GPU it is built for, and picked by the rules of DriverPick. After Alpine's AlpineBundle.ensureDriver (GPL-3.0-or-later).
 */
final class BundledDriver {
    private BundledDriver() {}

    private static final String ASSET = "bundled_driver", VERSION = "bundled_driver_version";
    /** The preference with the folder name of the driver the APK brought */
    static final String DIR = "bundled_driver_dir";
    private static boolean started;

    /** At the launcher's start, once the GPU's name is known (GpuGl.probe). A failure is a log line; the next start tries again */
    static synchronized void onStart(Context c) {
        String asset = BuildConfig.NX_BUNDLED_DRIVER;
        Context app = c.getApplicationContext();
        SharedPreferences p = Prefs.of(app);
        if (started || !DriverPick.due(asset, p.getString(ASSET, "")) || !DriverPick.fits(GpuGl.name())) return;
        started = true;
        new Thread(() -> {
            try (InputStream in = app.getAssets().open("drivers/" + asset)) {
                String before = p.getString(DIR, "");
                for (GpuDriver.Info i : GpuDriver.installed(app)) if (i.dir.getName().equals(before) && DriverPick.replaced(i.version, p.getString(VERSION, ""))) {
                    p.edit().putString(ASSET, asset).commit();
                    Log.i("nxnative", "GPU driver " + i.label() + " was installed over the APK's: it stays, and " + asset + " is not installed");
                    return;
                }
                GpuDriver.Info i = GpuDriver.install(app, in, asset.replaceAll("\\.zip$", ""));
                String now = i.dir.getName();
                boolean takes = DriverPick.takes(p.getString("gpu_driver", null), before);
                if (takes) GpuDriver.select(app, i);
                SharedPreferences.Editor e = p.edit().putString(ASSET, asset).putString(DIR, now).putString(VERSION, i.version);
                if (!before.isEmpty() && !before.equals(now)) {   // the games set to an earlier APK's driver follow to this one
                    String games = Prefs.gameKey("gpu_driver", "");
                    for (Map.Entry<String, ?> g : p.getAll().entrySet()) if (g.getKey().startsWith(games) && before.equals(g.getValue())) e.putString(g.getKey(), now);
                }
                e.commit();
                Log.i("nxnative", "GPU driver " + i.label() + " installed from the APK" + (takes ? " and picked" : ", the picked one stays"));
            } catch (Throwable e) {   // nothing on this thread may end the app
                Log.w("nxnative", "the APK's GPU driver " + asset + " was not installed: " + GpuDriver.why(e));
            }
        }, "bundled-driver").start();
    }
}
