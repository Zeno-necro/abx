"""The GPU driver the AYN edition's APK brings: the launcher's rules (DriverPick.java, on the JVM: DriverPickJvmTest; skipped without a JDK) and the build's
download (scripts/fetch_alpine_driver.py), which takes the driver zip only from the APK it names, both checked by SHA-256. No network."""
import hashlib
import importlib.util
import io
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'android/app/src/main/java/dev/nxnative/android/DriverPick.java'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/DriverPickJvmTest.java'

_spec = importlib.util.spec_from_file_location('fetch_alpine_driver', REPO / 'scripts/fetch_alpine_driver.py')
fetch = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(fetch)


def sha(b):
    return hashlib.sha256(b).hexdigest()


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class DriverPickJvm(unittest.TestCase):
    def test_rules(self):
        with tempfile.TemporaryDirectory() as d:
            r = subprocess.run(['javac', '-Xlint:all', '-Werror', '-d', d, str(SRC), str(TEST)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run(['java', '-cp', d, 'dev.nxnative.android.DriverPickJvmTest'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertTrue(r.stdout.startswith('ok '), r.stdout)


class Fetch(unittest.TestCase):
    def apk(self, driver, name='d.zip'):
        b = io.BytesIO()
        with zipfile.ZipFile(b, 'w') as z:
            z.writestr('assets/drivers/' + name, driver)
        return b.getvalue()

    def test_checked(self):
        a = self.apk(b'driver')
        self.assertEqual(fetch.driver_zip(a, sha(a), 'd.zip', sha(b'driver')), b'driver')
        with self.assertRaises(ValueError):
            fetch.driver_zip(a, sha(b'another APK'), 'd.zip', sha(b'driver'))
        with self.assertRaises(ValueError):
            fetch.driver_zip(a, sha(a), 'd.zip', sha(b'another driver'))
        with self.assertRaises(KeyError):
            fetch.driver_zip(a, sha(a), 'none.zip', sha(b'driver'))

    def test_pins_and_notice(self):
        commit = re.search(r'-([0-9a-f]{10})-p(\d+)\.zip$', fetch.DRIVER)
        d = REPO / 'android/drivers/alpine-turnip'
        for f in ('README.md', 'NOTICE.txt'):
            self.assertIn(commit.group(1), (d / f).read_text(encoding='utf-8'), f)
        self.assertEqual(len(list((d / 'patches').glob('*.patch'))), int(commit.group(2)))
        self.assertIn('THE SOFTWARE IS PROVIDED "AS IS"', (d / 'NOTICE.txt').read_text(encoding='utf-8'))


if __name__ == '__main__':
    unittest.main()
