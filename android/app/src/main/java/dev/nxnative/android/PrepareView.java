package dev.nxnative.android;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The shader preparation screen over the game's picture, which stands still (PrepareScreen has its rules and words): a ring with the percentage beside the title, the count and the
 * time left; under them what it is for, and Skip. Without them it is the cover of a game that is being stopped (stopping). It takes the touches: the on-screen controls lie under it.
 */
final class PrepareView extends FrameLayout {
    private final ProgressRing ring;
    private final TextView title, count, left;
    private final LinearLayout more;

    private PrepareView(Context c, int titleText) {
        super(c);
        setBackgroundColor(0xF20E0E12);
        setClickable(true);
        int u = Ui.dp(c, 8);
        LinearLayout words = new LinearLayout(c), head = new LinearLayout(c), all = new LinearLayout(c);
        words.setOrientation(LinearLayout.VERTICAL);
        words.setMinimumWidth(Ui.dp(c, 200));   // (the lines grow and shrink with the numbers: nothing beside them moves)
        title = line(c, 22, Color.WHITE, 0);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setText(Tx.s(titleText));
        title.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        count = line(c, 16, 0xE6FFFFFF, u / 2);
        left = line(c, 14, 0xB3FFFFFF, u / 4);
        words.addView(title);
        words.addView(count);
        words.addView(left);
        ring = new ProgressRing(c, Ui.col(c, R.color.bn_banana), true);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(ring, new LinearLayout.LayoutParams(Ui.dp(c, 88), Ui.dp(c, 88)));
        LinearLayout.LayoutParams wl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        wl.setMarginStart(3 * u);
        head.addView(words, wl);
        more = new LinearLayout(c);
        more.setOrientation(LinearLayout.VERTICAL);
        all.setOrientation(LinearLayout.VERTICAL);
        all.setPadding(3 * u, 2 * u, 3 * u, 2 * u);
        all.addView(head);
        all.addView(more);
        addView(all, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.CENTER));
    }

    /** The preparation: skip runs when the player taps Skip */
    PrepareView(Context c, Runnable skip) {
        this(c, R.string.game_shaders_title);
        int u = Ui.dp(c, 8);
        TextView note = line(c, 13, 0xB3FFFFFF, 2 * u);
        note.setText(Tx.s(R.string.game_shaders_note));
        note.setMaxWidth(Ui.dp(c, 440));
        more.addView(note);
        Button b = new Button(c);
        b.setText(Tx.s(R.string.game_check_skip));
        b.setAllCaps(false);
        b.setTextSize(15);
        b.setTextColor(Color.WHITE);
        b.setStateListAnimator(null);
        GradientDrawable g = new GradientDrawable();
        g.setColor(0x24FFFFFF);
        g.setStroke(Math.max(1, u / 8), 0x66FFFFFF);
        g.setCornerRadius(3 * u);
        b.setBackground(Ui.ripple(c, g));
        b.setPadding(4 * u, 0, 4 * u, 0);
        b.setOnClickListener(v -> skip.run());
        LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        bl.topMargin = 2 * u;
        more.addView(b, bl);
        TextView says = line(c, 12, 0x99FFFFFF, u / 2);
        says.setText(Tx.s(R.string.game_shaders_skip_note));
        says.setMaxWidth(Ui.dp(c, 440));
        more.addView(says);
    }

    /** The cover while the game is being stopped (GameActivity.stopGame): the ring goes round */
    static PrepareView stopping(Context c) {
        PrepareView v = new PrepareView(c, R.string.game_stopping);
        v.count.setVisibility(GONE);
        v.left.setVisibility(GONE);
        v.more.setVisibility(GONE);
        return v;
    }

    void set(PrepareScreen p) {
        ring.set(p.fraction());
        text(count, p.count());
        text(left, p.timeLeft());
        more.setVisibility(p.ending() ? INVISIBLE : VISIBLE);
    }

    private static void text(TextView t, String s) { if (!s.contentEquals(t.getText())) t.setText(s); }

    private static TextView line(Context c, int sp, int color, int top) {
        TextView t = new TextView(c);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setPadding(0, top, 0, 0);
        return t;
    }
}
