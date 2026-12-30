package dev.nxnative.android;

import java.util.List;

/**
 * A lower Resolution for the next start once the phone has slowed itself down (Game settings › Performance; GameActivity asks every few seconds while the game runs). A Galaxy S10
 * held 27 to 29 fps in Mario Kart World for a minute or two, then cut its clocks by a third and stayed at 14. The game takes its scene's height when it starts, so the running
 * game keeps what it has: the choice moves to the next lower fixed height, once a run, and the player sees it in Resolution and can set it back.
 * It takes all three for a minute: well below the cap, the performance cores held below their top clock, and the GPU busy for most of the time a frame has (where it is
 * not, fewer lines would not help). No Android classes: the JVM test runs it
 */
final class StepDown {
    /** Below this share of the cap the game is slow; below this share of their top clock the cores are held back; the GPU's part of a frame's time from which fewer lines help */
    static final float SLOW = 0.8f, CUT = 0.75f, GPU = 0.8f;
    /** How long it takes, in seconds; a good stretch takes back as much time as it lasts */
    static final float HOLD = 60;

    private float bad;
    private boolean done;

    /**
     * One look, seconds after the last: the game's frames a second, its cap (0: none, 60 is what it aims at), the GPU's ms a frame (below 0: not known), the performance cores'
     * highest allowed clock as a share of their top one (NaN: not known). True once: the next start should draw fewer lines
     */
    boolean look(float seconds, float fps, int cap, float gpuMs, float cpu) {
        if (done) return false;
        int want = cap > 0 ? Math.min(cap, 60) : 60;
        boolean slow = fps > 0 && fps < SLOW * want && cpu > 0 && cpu < CUT && (gpuMs < 0 || gpuMs >= GPU * 1000 / want);
        bad = slow ? bad + seconds : Math.max(0, bad - seconds);
        done = bad >= HOLD;
        return done;
    }

    /** The preset below a choice: of those the host sets at the start (ResPresets.atStart) the one with the most lines that still draws fewer; null: none, or a choice that is no preset */
    static ResPresets.Preset next(String titleId, List<ResPresets.Preset> ps, String choice) {
        ResPresets.Preset cur = ResPresets.of(ps, choice), best = null;
        if (cur == null) return null;
        for (ResPresets.Preset p : ps)
            if (ResPresets.atStart(titleId, p) && SpeedSetup.lines(p) < SpeedSetup.lines(cur) && (best == null || p.height > best.height)) best = p;
        return best;
    }

    /** Whether a game has such presets: its settings then show the switch */
    static boolean offered(String titleId, List<ResPresets.Preset> ps) {
        for (ResPresets.Preset p : ps) if (ResPresets.atStart(titleId, p)) return true;
        return false;
    }
}
