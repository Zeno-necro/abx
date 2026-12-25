#!/usr/bin/env python3
"""Fetch the GPU driver the AYN edition carries: Alpine's Turnip for the Adreno 740 (android/drivers/alpine-turnip/README.md).

    python3 scripts/fetch_alpine_driver.py <folder>

Downloads Alpine's release APK, takes the driver zip out of it and writes it to <folder>; prints the zip's path (for gradlew -PnxBundleDriver=<path>).
The APK and the zip must have the SHA-256 sums below: anything else is an error, and nothing is written.
"""
import hashlib
import io
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

APK_URL = 'https://github.com/AlpineBuilds/alpine-releases/releases/download/v2.0.771/Alpine-test-2.0.771-Thor-Max.apk'
APK_SHA256 = '4b7054b708eb479a35d6b1cea269a05424c8bfcc1ae12fcc6ad75c9954e811aa'
DRIVER = 'Alpine-Turnip-27.0.0-devel-Thor-Max-a9441627c9-p5.zip'
DRIVER_SHA256 = '405ecedd7a9e6ba9c9e1e5d1eb7af3df24bbe48aee5c7e7946469b1ff26b6adb'
MAX_APK = 256 << 20


def checked(data, want, what):
    got = hashlib.sha256(data).hexdigest()
    if got != want:
        raise ValueError(f'{what}: SHA-256 {got}, expected {want}')
    return data


def driver_zip(apk, apk_sha=APK_SHA256, name=DRIVER, zip_sha=DRIVER_SHA256):
    """The driver zip's bytes out of the APK's bytes, both checked"""
    with zipfile.ZipFile(io.BytesIO(checked(apk, apk_sha, 'the APK'))) as z:
        return checked(z.read('assets/drivers/' + name), zip_sha, name)


def download(url, tries=4):
    for k in range(tries):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'driver-fetch'}), timeout=60) as r:
                data = r.read(MAX_APK + 1)
            if len(data) > MAX_APK:
                raise ValueError('the download is larger than an APK of this app')
            return data
        except OSError as e:
            if k == tries - 1:
                raise
            print(f'{e}: again in {5 * (k + 1)} s', file=sys.stderr)
            time.sleep(5 * (k + 1))


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        data = driver_zip(download(APK_URL))
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as e:
        print(f'error: {e}', file=sys.stderr)
        return 1
    out = Path(argv[1]).resolve() / DRIVER
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
