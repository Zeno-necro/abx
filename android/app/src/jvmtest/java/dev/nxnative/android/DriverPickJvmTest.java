package dev.nxnative.android;

/** DriverPick on the JVM (dm/tools/tests/test_android_bundled_driver.py) */
public final class DriverPickJvmTest {
    private static int n;
    private static void check(boolean ok, String what) { n++; if (!ok) throw new AssertionError(what); }

    public static void main(String[] a) {
        check(DriverPick.fits("Adreno 740"), "the Thor's GPU");
        for (String g : new String[] {null, "", "Adreno 640", "Adreno 750", "Adreno 830", "Adreno 7401", "Mali-G715"}) check(!DriverPick.fits(g), "not for " + g);
        check(!DriverPick.due("", "") && !DriverPick.due(null, ""), "an APK without a driver");
        check(DriverPick.due("a.zip", "") && DriverPick.due("b.zip", "a.zip"), "a first or another driver");
        check(!DriverPick.due("a.zip", "a.zip"), "once per driver (also after the player removed it)");
        check(DriverPick.takes(null, ""), "nothing was ever picked");
        check(!DriverPick.takes("", "") && !DriverPick.takes("", "Alpine"), "System picked by the player stays");
        check(!DriverPick.takes("T31", "") && !DriverPick.takes("T31", "Alpine"), "another driver picked stays");
        check(DriverPick.takes("Alpine", "Alpine"), "an earlier APK's driver is followed by the new one");
        check(DriverPick.offered("Alpine", "Alpine", null) && DriverPick.offered("Alpine", "Alpine", "Alpine"), "the brought driver while it is the pick");
        check(!DriverPick.offered("Alpine", "Alpine", "") && !DriverPick.offered("Alpine", "Alpine", "T31"), "not over System or another pick");
        check(DriverPick.offered("T31", "Alpine", "") && DriverPick.offered("T31", "", ""), "a driver the player installed: as before");
        check(DriverPick.replaced("p7", "p5") && !DriverPick.replaced("p5", "p5"), "a build the player installed over the brought one is theirs");
        System.out.println("ok " + n);
    }
}
