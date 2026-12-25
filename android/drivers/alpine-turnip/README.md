# The GPU driver in the AYN edition: Alpine's Turnip

The Android 13 edition's APK carries one custom GPU driver, the Turnip that [Alpine](https://github.com/AlpineBuilds/alpine-releases) builds for the AYN Thor (Snapdragon 8 Gen 2, Adreno 740). The Android 12
edition carries none: the driver is built for Android 13.

| | |
|---|---|
| Taken from | Alpine test v2, build 771 (2026-12-25), `assets/drivers/` of its APK, unchanged |
| Driver | Mesa 27.0.0-devel at `a9441627c9` (2026-12-21) with the five patches in [patches](patches) |
| Licence | Mesa and Turnip: MIT ([NOTICE.txt](NOTICE.txt), which the APK carries beside the driver). Alpine's build script and patches come from its source archive, GPL-3.0-or-later |

No driver binary is in this repository. `scripts/fetch_alpine_driver.py` downloads Alpine's APK, checks it and the driver zip against the SHA-256 sums written in the script, and hands the zip to the build
(`-PnxBundleDriver=<zip>`). A changed file stops the build.

What the app does with it (`BundledDriver.java`, the rules in `DriverPick.java`): on an Adreno 740 it installs the driver once, at the first start of an APK that brings a new one. It becomes the main screen's
GPU driver only when none was ever picked there, or when the pick is the driver an earlier APK brought. A driver or **System** picked by the player stays, and so does a newer Alpine driver
downloaded over the brought one. On other GPUs nothing is installed.

To make the driver from source instead (Linux or macOS, the NDK, and the packages the script names):

```
MESA_COMMIT=a9441627c9a2e98470315328e392680e56043a9a android/drivers/alpine-turnip/build_turnip_thor.sh <work dir>
```

To move to a newer Alpine driver: change the pins at the top of `scripts/fetch_alpine_driver.py`, and the patches, the script and the table here from that release's source archive.
