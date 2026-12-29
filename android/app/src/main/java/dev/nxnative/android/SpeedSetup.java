package dev.nxnative.android;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.function.Function;

/**
 * A game's setup for a frame rate (game.tsv fps_setup row, dm/games/README.md "A setup for a frame rate"; Game settings › Performance): the few settings its measurements showed
 * to matter, put in place with one button once the card has listed what that changes. The row is "&lt;fps&gt; &lt;setting&gt;=&lt;value&gt; …": res_preset (a Resolution choice; one
 * that draws fewer lines stays), fps_cap, option.&lt;ENV&gt; (a profile option row, on or off), adv.&lt;KEY&gt; (a row of the Advanced pages: a value it takes, or auto for no
 * value of this game's own) and offer=option.&lt;ENV&gt; (an option the card only shows, the player's own choice). What the row does not name stays as the player set it.
 * No Android classes: the JVM test runs it.
 */
final class SpeedSetup {
    static final String ADV = "adv.", AUTO = "auto", OFFER = "offer";

    final int fps;
    final Map<String, String> set;   // setting -> value, in the row's order
    final List<String> offers;   // the environment names of the options it offers

    private SpeedSetup(int fps, Map<String, String> set, List<String> offers) {
        this.fps = fps; this.set = Collections.unmodifiableMap(set); this.offers = Collections.unmodifiableList(offers);
    }

    /** build.gradle fpsSetupOf's column (Profile.fpsSetup), the row's words; null for none (or one the build would have refused) */
    static SpeedSetup parse(String col) {
        String[] w = col == null ? new String[0] : col.trim().split("\\s+");
        if (w.length < 2 || !w[0].matches("[1-9][0-9]{0,2}")) return null;
        Map<String, String> set = new LinkedHashMap<>();
        List<String> offers = new ArrayList<>();
        for (int i = 1; i < w.length; i++) {
            int eq = w[i].indexOf('=');
            if (eq <= 0 || eq == w[i].length() - 1) return null;
            String k = w[i].substring(0, eq), v = w[i].substring(eq + 1);
            if (!k.equals(OFFER)) set.put(k, v);
            else if (v.startsWith(Recommend.OPTION)) offers.add(v.substring(Recommend.OPTION.length()));
        }
        return set.isEmpty() ? null : new SpeedSetup(Integer.parseInt(w[0]), set, offers);
    }

    /** One setting the setup would change: its value now and the one it gets, both in the row's words */
    static final class Change {
        final String setting, now, want;
        Change(String setting, String now, String want) { this.setting = setting; this.now = now; this.want = want; }
        @Override public String toString() { return setting + " " + now + " -> " + want; }
    }

    /** The settings that are not as the row has them, in its order. now: a setting's value in the row's words (adv.&lt;KEY&gt;: auto without a value of this game's own) */
    List<Change> changes(Function<String, String> now, List<ResPresets.Preset> presets) {
        List<Change> out = new ArrayList<>();
        for (Map.Entry<String, String> e : set.entrySet()) {
            String k = e.getKey(), want = e.getValue(), have = now.apply(k);
            if (want.equals(have) || k.equals(Recommend.RES_PRESET) && !heavier(presets, have, want)) continue;
            out.add(new Change(k, have, want));
        }
        return out;
    }

    /** Whether the Resolution choice have draws more lines than want; a window and scene set apart (Advanced) count as more */
    private static boolean heavier(List<ResPresets.Preset> ps, String have, String want) {
        ResPresets.Preset h = ResPresets.of(ps, have), w = ResPresets.of(ps, want);
        return w != null && (h == null || lines(h) > lines(w));
    }

    /** The lines a preset draws: its own scene's, or up to its window's with the game's own palette (a window that is the game's own: the most) */
    private static int lines(ResPresets.Preset p) {
        if (p.overlay()) return p.height;
        try { return Integer.parseInt(p.window.substring(p.window.indexOf('x') + 1).trim()); } catch (NumberFormatException e) { return Integer.MAX_VALUE; }
    }
}
