package dev.nxnative.android;

/** When the GPU driver an APK brings is installed and when it becomes the main screen's pick (BundledDriver). No Android classes: DriverPickJvmTest runs it */
final class DriverPick {
    private DriverPick() {}

    /** The driver is built and tuned for the Adreno 740 alone (android/drivers/alpine-turnip/README.md). gpu: Readiness.gpuName, null when the GPU is not known */
    static boolean fits(String gpu) { return gpu != null && gpu.matches("(?i)Adreno\\s*740"); }

    /** Whether this APK's driver still has to be installed: it brings one (asset) and the last one installed from an APK was another */
    static boolean due(String asset, String installed) { return asset != null && !asset.isEmpty() && !asset.equals(installed); }

    /**
     * Whether the driver just installed becomes the main screen's pick: only when none was ever picked there (picked null; "" is System, which stays), or when the pick is
     * the driver an earlier APK brought (before, "" for none). A driver the player picked stays
     */
    static boolean takes(String picked, String before) { return picked == null || (!before.isEmpty() && picked.equals(before)); }

    /**
     * Whether the player installed another build over the driver an APK brought (Alpine's builds of one Mesa commit share their name, so their folder): its version now is
     * not the one the APK's install wrote. It is the player's then, and a later APK's driver does not replace it
     */
    static boolean replaced(String version, String brought) { return !version.equals(brought); }

    /**
     * Whether an installed driver may be a game's recommended one (Prefs.recommendedDriver): any but the one an APK brought (brought, "" for none), which is left out while
     * the main screen's pick (picked: null for never set, "" for System) is another
     */
    static boolean offered(String driver, String brought, String picked) { return !driver.equals(brought) || picked == null || picked.equals(brought); }
}
