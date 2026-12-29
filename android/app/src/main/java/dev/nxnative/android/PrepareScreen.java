package dev.nxnative.android;

import java.text.NumberFormat;

/**
 * The shader preparation screen's rules and words (android/README.md, "Preparing shaders at the start"; pure Java: dm/tools/tests/test_android_preparescreen.py runs it on the JVM).
 * The host holds the game's first submission until the pipelines earlier runs needed are made (vka_pso.c "The boot hold", DM_VK_PREPARE) and answers Native.prepareStatus() with
 * "" (nothing to show: not begun, or it may be over in a moment), "&lt;done&gt; &lt;total&gt; &lt;seconds left, -1 not known yet&gt;" (vka_prep.h vkprep_status) or "-" (over, or
 * not coming in this run). GameActivity asks, PrepareView draws.
 */
final class PrepareScreen {
    final int done, total, seconds;
    private PrepareScreen(int done, int total, int seconds) { this.done = done; this.total = total; this.seconds = seconds; }

    /** The host's answer as numbers; null when there is nothing to show */
    static PrepareScreen parse(String status) {
        if (status == null) return null;
        String[] f = status.trim().split(" ");
        if (f.length != 3) return null;
        try {
            int d = Integer.parseInt(f[0]), t = Integer.parseInt(f[1]), s = Integer.parseInt(f[2]);
            return d < 0 || t <= 0 ? null : new PrepareScreen(Math.min(d, t), t, Math.max(s, -1));
        } catch (NumberFormatException e) { return null; }
    }

    /** The hold is over, or this run has none: no need to ask again */
    static boolean over(String status) { return status != null && status.trim().equals("-"); }

    float fraction() { return done / (float) total; }

    /** The list is done with, or was skipped: the game goes on in a moment */
    boolean ending() { return done >= total; }

    String count() {
        NumberFormat n = NumberFormat.getIntegerInstance();
        return Words.s("game_shaders_count", "%1$s of %2$s", n.format(done), n.format(total));
    }

    /** The time left in words: in steps of 5 seconds under a minute and a half and in whole minutes above, rounded up, so the line does not jump at every look */
    String timeLeft() {
        if (ending()) return Words.s("game_shaders_starting", "Starting the game…");
        if (seconds < 0) return Words.s("game_shaders_time_unknown", "Working out the time left…");
        if (seconds <= 5) return Words.s("game_shaders_almost_done", "Almost done");
        if (seconds <= 90) return Words.s("game_shaders_seconds_left", "About %1$d s left", (seconds + 4) / 5 * 5);
        return Words.s("game_shaders_minutes_left", "About %1$d min left", (seconds + 59) / 60);
    }
}
