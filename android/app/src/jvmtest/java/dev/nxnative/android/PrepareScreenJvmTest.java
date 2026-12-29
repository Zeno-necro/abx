package dev.nxnative.android;

import java.util.Locale;

/**
 * PrepareScreen on the JVM, driven by dm/tools/tests/test_android_preparescreen.py. Commands, one per run:
 * <pre>
 * show &lt;status&gt;...    → for each: "null", or "&lt;done&gt;|&lt;total&gt;|&lt;fraction, 2 digits&gt;|&lt;ending&gt;|&lt;count&gt;|&lt;time left&gt;"
 * over &lt;status&gt;...    → for each: "true" or "false"
 * </pre>
 */
public final class PrepareScreenJvmTest {
    public static void main(String[] a) {
        Locale.setDefault(Locale.US);
        for (int i = 1; i < a.length; i++) {
            if (a[0].equals("over")) { System.out.println(PrepareScreen.over(a[i])); continue; }
            PrepareScreen p = PrepareScreen.parse(a[i]);
            System.out.println(p == null ? "null" : p.done + "|" + p.total + "|" + String.format(Locale.ROOT, "%.2f", p.fraction()) + "|" + p.ending() + "|" + p.count() + "|" + p.timeLeft());
        }
        if (PrepareScreen.parse(null) != null || PrepareScreen.over(null)) throw new IllegalStateException("null");
    }
}
