package dev.nxnative.android;

import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * SpeedSetup (a game's setup for a frame rate) on the JVM: the row's words, what it would change against what the player has, in the row's order, a Resolution that draws fewer
 * lines left alone, an Advanced value taken back to Auto, the options it only offers. args[0]: Mario Kart World's column as build.gradle makes it. Prints "ok" or throws
 */
public final class SpeedSetupJvmTest {
    private static void check(boolean c, String what) { if (!c) throw new AssertionError(what); }

    public static void main(String[] args) {
        List<ResPresets.Preset> ps = ResPresets.parse("standard|Standard|1920x1080|default|0|0|0|open;performance|Performance|1280x720|default|0|0|0|open;own|Own|original|default|0|0|0|open;"
                + "low|480p|848x480|fixed|480|848|480|open;low432|432p|768x432|fixed|432|768|432|open;low360|360p|640x360|fixed|360|640|360|open");
        check(ps.size() == 6, "presets: " + ps);

        for (String bad : new String[] {null, "", "60", "fast fps_cap=60", "0 fps_cap=60", "60 fps_cap", "60 fps_cap=", "60 =60", "60 offer=option.DM_X"})
            check(SpeedSetup.parse(bad) == null, "no row, or a malformed one: " + bad);

        SpeedSetup s = SpeedSetup.parse("60 res_preset=low fps_cap=60 option.DM_X=on adv.DM_A=1 adv.DM_B=auto offer=option.DM_Y");
        check(s.fps == 60 && s.set.size() == 5 && s.offers.equals(List.of("DM_Y")), "the row's parts: " + s.set + " " + s.offers);
        Map<String, String> now = new HashMap<>(Map.of("res_preset", "performance", "fps_cap", "30", "option.DM_X", "off", "adv.DM_A", "auto", "adv.DM_B", "0"));
        check(s.changes(now::get, ps).toString().equals("[res_preset performance -> low, fps_cap 30 -> 60, option.DM_X off -> on, adv.DM_A auto -> 1, adv.DM_B 0 -> auto]"),
              "what it would change: " + s.changes(now::get, ps));
        now.putAll(Map.of("res_preset", "low", "fps_cap", "60", "option.DM_X", "on", "adv.DM_A", "1", "adv.DM_B", "auto"));
        check(s.changes(now::get, ps).isEmpty(), "in place: nothing to change");

        // Resolution is "at most": fewer lines stay, more lines, the game's own window and a window and scene set apart come down
        for (String id : new String[] {"low432", "low360"}) { now.put("res_preset", id); check(s.changes(now::get, ps).isEmpty(), id + " draws fewer lines: it stays"); }
        for (String id : new String[] {"standard", "performance", "own", ResPresets.ADVANCED}) {
            now.put("res_preset", id);
            check(s.changes(now::get, ps).toString().equals("[res_preset " + id + " -> low]"), id + " comes down to 480p: " + s.changes(now::get, ps));
        }
        SpeedSetup p = SpeedSetup.parse("60 res_preset=performance");
        now.put("res_preset", "low");
        check(p.changes(now::get, ps).isEmpty(), "480p stays under a setup for 720p");
        now.put("res_preset", "standard");
        check(p.changes(now::get, ps).size() == 1, "1080p comes down to 720p");

        // Mario Kart World's own row
        SpeedSetup m = SpeedSetup.parse(args[0]);
        check(m != null && m.fps == 60 && "low".equals(m.set.get(Recommend.RES_PRESET)) && "60".equals(m.set.get(Recommend.FPS_CAP)) && m.offers.equals(List.of("DM_MKW_HIDE_MAP")), args[0]);
        System.out.println("ok");
    }
}
