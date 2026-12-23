package dev.nxnative.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.SystemClock;
import android.view.View;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Lossless Scaling frame generation (LSFG): the user's own Lossless.dll and the settings. The DLL is never part of the APK: the launcher looks for it in a few known places on
 * the phone's storage (it has All files access) and then in a few likely folders, takes the first usable one (LsfgDll), and keeps a copy in the app's private files; the user
 * can also pick it by hand, and a picked file is kept until the player asks for the search again. The host reads
 * the copy (DM_LSFG_DLL) and the settings (DM_LSFG*), and takes changes made while the game runs through Native.frameGenSet.
 */
final class Lsfg {
    private Lsfg() {}

    /** The places looked in, in order; then the app's own folders, an earlier copy, and the likely folders under STORAGE (LsfgDll.FOLDERS) */
    private static final String STORAGE = "/storage/emulated/0";
    static final String[] KNOWN = {STORAGE + "/Documents/Emulation/bios/Lossless.dll", STORAGE + "/Switch2/Lossless.dll", STORAGE + "/Download/Lossless.dll"};
    static final int[] MULTS = {2, 3, 4}, TARGETS = {0, 60, 90, 120}, FLOWS = {25, 50, 75, 100};

    static File privateCopy(Context c) { return new File(c.getFilesDir(), "lsfg/Lossless.dll"); }

    private static SharedPreferences prefs(Context c) { return Prefs.of(c); }
    static boolean on(Context c) { return prefs(c).getBoolean("lsfg", false); }
    static int multiplier(Context c) { return prefs(c).getInt("lsfg_mult", 2); }
    static int target(Context c) { return prefs(c).getInt("lsfg_target", 0); }
    /** Motion estimation resolution, % of the picture: 50 by default (at 1280x720 on an Adreno 740, 3x at the game's own 33 fps where 100 % was not worth one
     *  generated frame). The old Auto (0) was the full size: read as 100 */
    static int flow(Context c) { int v = prefs(c).getInt("lsfg_flow", 50); return v <= 0 ? 100 : v; }

    /** Where the DLL in use came from (for the main screen and the log) */
    static String note = "";

    /** Whether the last find had no file to use: the note then says why (the in-game panel shows it, {@link #status}) */
    private static boolean none;
    /** Whether the last find passed over a file it found, one that cannot be used: the note names it, and to put the DLL in a folder is no advice then */
    static boolean passedOver;
    /** When the search beyond the known places last found nothing (SystemClock.elapsedRealtime; 0 = not searched): the settings row does not search again within SEARCH_AGAIN_MS */
    private static long searchedAt;
    private static final long SEARCH_AGAIN_MS = 30_000;
    /** A picked file larger than this is not copied to be looked at (Lossless.dll has a few MB) */
    private static final long MAX_BYTES = 256L << 20;

    /** in into a file beside to, checked there, then in to's place: an unusable or broken file never replaces a working copy. OK = to is the new file */
    private static LsfgDll.State replace(InputStream in, File to) throws IOException {
        File dir = to.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        File tmp = new File(to.getPath() + ".part");
        try {
            long all = 0;
            try (OutputStream out = new FileOutputStream(tmp)) {
                byte[] b = new byte[1 << 16]; int n;
                while ((n = in.read(b)) > 0) {
                    if ((all += n) > MAX_BYTES) return LsfgDll.State.NOT_DLL;
                    out.write(b, 0, n);
                }
            }
            LsfgDll.State s = LsfgDll.check(tmp);
            if (s == LsfgDll.State.OK && !tmp.renameTo(to)) throw new IOException("cannot replace " + to);
            return s;
        } finally {
            tmp.delete();   // (nothing left to delete after the rename)
        }
    }

    /** What is wrong with a file, in words */
    private static String why(LsfgDll.State s) {
        return Tx.s(s == LsfgDll.State.NO_SHADERS ? R.string.game_dll_lacks_shaders : s == LsfgDll.State.NOT_VULKAN ? R.string.game_dll_not_for_vulkan : s == LsfgDll.State.NOT_DLL ? R.string.game_that_file_is_not_a : R.string.game_dll_cannot_be_read);
    }

    /** A file found at f as the private copy (copied when it differs): null = in use, "" = no file there, else why it is passed over */
    private static String take(File f, File copy) {
        LsfgDll.State s = LsfgDll.checked(f);
        if (s == LsfgDll.State.MISSING) return "";
        if (s != LsfgDll.State.OK) return Tx.s(R.string.game_dll_cannot_be_used, f.getPath(), why(s));
        try {
            if (LsfgDll.checked(copy) != LsfgDll.State.OK || copy.length() != f.length() || copy.lastModified() != f.lastModified()) {
                try (InputStream in = new FileInputStream(f)) { s = replace(in, copy); }
                if (s != LsfgDll.State.OK) return Tx.s(R.string.game_dll_cannot_be_used, f.getPath(), why(s));
                copy.setLastModified(f.lastModified());
            }
            return null;
        } catch (IOException | SecurityException e) {
            return Tx.s(R.string.game_dll_could_not_be_copied, f.getPath(), e.getMessage());
        }
    }

    /** The private copy is a file the player picked: no file found elsewhere takes its place */
    static boolean picked(Context c) { return prefs(c).getBoolean("lsfg_picked", false); }

    /**
     * The DLL to use: the copy of a picked file while it is usable, else the first known place that has a usable one (copied into private files when the copy differs from it),
     * else an earlier copy, else the first usable one of the search in the likely folders ({@link LsfgDll#search}). An unusable file is passed over and named in the note. Null = none, the note says why.
     */
    static File find(Context c) { return find(c, true, false); }

    /** The player asks for the search again: the picked file no longer goes first, and every place is looked in before an earlier copy is taken */
    static File searchAgain(Context c) {
        prefs(c).edit().remove("lsfg_picked").commit();
        return find(c, true, true);
    }

    /** search: false for the settings row, which asks at every return to the screen: folders searched in vain a moment ago are not searched again */
    static File find(Context c, boolean search) { return find(c, search, false); }

    /** again: an earlier copy is taken only when the search finds nothing either */
    private static File find(Context c, boolean search, boolean again) {
        File copy = privateCopy(c), ext = c.getExternalFilesDir(null);
        if (picked(c)) {
            if (LsfgDll.checked(copy) == LsfgDll.State.OK) { none = passedOver = false; note = Tx.s(R.string.game_lossless_dll_picked_by_hand); return copy; }
            prefs(c).edit().remove("lsfg_picked").commit();   // gone or broken: the places again
        }
        List<File> places = new ArrayList<>();
        for (String p : KNOWN) places.add(new File(p));
        if (ext != null) places.add(new File(ext, LsfgDll.NAME));
        String bad = "";   // the first file passed over, and why
        none = passedOver = false;
        for (File f : places) {
            String w = take(f, copy);
            if (w == null) { note = Tx.s(R.string.game_dll_from, f.getPath()); return copy; }
            if (bad.isEmpty()) bad = w;
        }
        LsfgDll.State had = LsfgDll.checked(copy);
        if (had == LsfgDll.State.OK && !again) { note = Tx.s(R.string.game_lossless_dll_the_copy_picked) + (bad.isEmpty() ? "" : ". " + bad); return copy; }
        long now = SystemClock.elapsedRealtime();
        passedOver = !bad.isEmpty();
        if (!search && searchedAt != 0 && now - searchedAt < SEARCH_AGAIN_MS) { none = true; if (!bad.isEmpty()) note = bad; return null; }   // else the note stays the last search's
        for (File f : LsfgDll.search(new File(STORAGE))) {
            String w = take(f, copy);
            if (w == null) { note = Tx.s(R.string.game_dll_from, f.getPath()); return copy; }
            if (bad.isEmpty()) bad = w;
        }
        if (had == LsfgDll.State.OK) { passedOver = false; note = Tx.s(R.string.game_lossless_dll_the_copy_picked) + (bad.isEmpty() ? "" : ". " + bad); return copy; }
        passedOver = !bad.isEmpty();   // (not for the app's own copy below: the player cannot reach that one)
        if (bad.isEmpty() && had != LsfgDll.State.MISSING) bad = Tx.s(R.string.game_dll_cannot_be_used, copy.getPath(), why(had));
        searchedAt = now;
        none = true;
        note = bad.isEmpty() ? Tx.s(R.string.game_dll_not_found) : bad;
        return null;
    }

    /** The manual pick (the fallback when it is in none of the places looked in): checked, then copied into private files; a copy already there stays when it is not usable. Null = done, else the error. */
    static String install(Context c, Uri uri) {
        File copy = privateCopy(c);
        try (InputStream in = c.getContentResolver().openInputStream(uri)) {
            if (in == null) return "cannot open " + uri;
            LsfgDll.State s = replace(in, copy);
            if (s != LsfgDll.State.OK) return why(s) + (LsfgDll.checked(copy) == LsfgDll.State.OK ? ". " + Tx.s(R.string.game_dll_earlier_copy_stays) : "");
        } catch (IOException | SecurityException e) { return e.getMessage(); }
        prefs(c).edit().putBoolean("lsfg_picked", true).commit();
        none = passedOver = false;
        note = Tx.s(R.string.game_lossless_dll_picked_by_hand);
        return null;
    }

    /** The host's status (Native.frameGenStatus) for the player: its reason; when it was given no DLL, why the launcher had none (find's note) */
    static String status(String host) {
        int sp = host.indexOf(' ');
        String s = sp > 0 ? host.substring(sp + 1) : host;
        return none && !note.isEmpty() && s.startsWith("no Lossless.dll") ? note : s;
    }

    /** The host's switches for a run (env.txt lines come after these and win) */
    static void env(Context c, List<String> env) {
        File dll = find(c);
        if (dll != null) env.add("DM_LSFG_DLL=" + dll.getPath());
        env.add("DM_LSFG=" + (on(c) ? 1 : 0));
        env.add("DM_LSFG_MULT=" + multiplier(c));
        env.add("DM_LSFG_TARGET=" + target(c));
        env.add("DM_LSFG_FLOW=" + flow(c));
    }

    private static RadioGroup choice(Context c, int[] values, int current, String[] labels, java.util.function.IntConsumer pick) {
        RadioGroup g = new RadioGroup(c);
        g.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < values.length; i++) {
            RadioButton b = new RadioButton(c);
            b.setText(labels[i]);
            b.setId(1000 + i);
            g.addView(b);
            if (values[i] == current) b.setChecked(true);
        }
        g.setOnCheckedChangeListener((gr, id) -> pick.accept(values[id - 1000]));
        return g;
    }

    /** The settings rows (main screen dialog and the in-game panel); apply runs after each change (in game: Native.frameGenSet). Returns the status line (null without LSFG in this build) */
    static TextView rows(Context c, LinearLayout box, String status, Runnable apply) {
        TextView head = new TextView(c);
        head.setText(Tx.s(R.string.game_frame_generation_lossless_scaling_yo));
        head.setPadding(0, 24, 0, 0);
        box.addView(head);
        if (!BuildConfig.NX_LSFG) { TextView t = new TextView(c); t.setText(Tx.s(R.string.game_not_in_this_build_built)); box.addView(t); return null; }
        // The options only where they apply: everything below the switch only with frame generation on; the frames per game frame only with a fixed rate (with a
        // target the multiplier follows the target)
        LinearLayout opts = new LinearLayout(c), fixed = new LinearLayout(c);
        opts.setOrientation(LinearLayout.VERTICAL); fixed.setOrientation(LinearLayout.VERTICAL);
        Runnable vis = () -> { opts.setVisibility(on(c) ? View.VISIBLE : View.GONE); fixed.setVisibility(target(c) == 0 ? View.VISIBLE : View.GONE); };
        CheckBox on = new CheckBox(c);
        on.setText(Tx.s(R.string.game_frame_generation_lsfg));
        on.setChecked(on(c));
        on.setOnCheckedChangeListener((b, v) -> { prefs(c).edit().putBoolean("lsfg", v).commit(); vis.run(); apply.run(); });
        box.addView(on);
        TextView st = new TextView(c);
        st.setText(status);
        st.setTextSize(12);
        box.addView(st);
        TextView l2 = new TextView(c); l2.setText(Tx.s(R.string.game_target_frame_rate)); opts.addView(l2);
        opts.addView(choice(c, TARGETS, target(c), new String[]{Tx.s(R.string.game_fixed), "60", "90", "120"}, v -> { prefs(c).edit().putInt("lsfg_target", v).commit(); vis.run(); apply.run(); }));
        TextView l1 = new TextView(c); l1.setText(Tx.s(R.string.game_frames_per_game_frame)); fixed.addView(l1);
        fixed.addView(choice(c, MULTS, multiplier(c), new String[]{"2x", "3x", "4x"}, v -> { prefs(c).edit().putInt("lsfg_mult", v).commit(); apply.run(); }));
        opts.addView(fixed);
        TextView l3 = new TextView(c); l3.setText(Tx.s(R.string.game_motion_estimation_resolution_lower_i)); opts.addView(l3);
        opts.addView(choice(c, FLOWS, flow(c), new String[]{"25%", "50%", "75%", "100%"}, v -> { prefs(c).edit().putInt("lsfg_flow", v).commit(); apply.run(); }));
        TextView mode = new TextView(c);   // Eden ports only the performance shader set (lossless_dll.h PerformanceShader); the quality set would need its own chain
        mode.setText(Tx.s(R.string.game_mode_performance_the_only_shader));
        mode.setTextSize(12);
        opts.addView(mode);
        box.addView(opts);
        vis.run();
        return st;
    }

    static void push(Context c) { Native.frameGenSet(on(c), multiplier(c), target(c), flow(c)); }
}
