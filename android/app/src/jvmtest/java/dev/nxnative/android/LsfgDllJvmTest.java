package dev.nxnative.android;

import java.io.File;

/**
 * LsfgDll on the JVM, driven by dm/tools/tests/test_android_lsfgdll.py. Commands, one per run:
 * <pre>
 * check &lt;file&gt; ...     → one line per file: its state
 * search &lt;storage&gt;     → one line per file found: its path under the storage, with '/'
 * </pre>
 */
public final class LsfgDllJvmTest {
    public static void main(String[] a) {
        if (a[0].equals("check")) {
            for (int i = 1; i < a.length; i++) {
                LsfgDll.State s = LsfgDll.check(new File(a[i]));
                if (LsfgDll.checked(new File(a[i])) != s || LsfgDll.checked(new File(a[i])) != s) throw new AssertionError("remembered: " + a[i]);
                System.out.println(s);
            }
        } else if (a[0].equals("search")) {
            File root = new File(a[1]);
            for (File f : LsfgDll.search(root)) System.out.println(root.toPath().relativize(f.toPath()).toString().replace(File.separatorChar, '/'));
        } else throw new IllegalArgumentException(a[0]);
    }
}
