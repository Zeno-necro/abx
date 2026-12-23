"""The launcher's search for the user's own Lossless.dll (LsfgDll.java, Lsfg.java): which file the frame generation can use (a synthetic PE image with stand-in resources, never a
real DLL), the bounded search in the likely folders in any letter case, and by reading: the same shader IDs as the host's loader, a file checked before it replaces the private
copy, and the status texts. The JVM part (android/app/src/jvmtest's LsfgDllJvmTest) is skipped without a JDK."""
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'android/app/src/main/java/dev/nxnative/android'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/LsfgDllJvmTest.java'
IDS = [255, 256, *range(280, 303)]


def pe(ids, word=0x07230203, plus=True):
    """A PE image with one section, its resources: RCDATA entries of these IDs, each 20 bytes that start with word"""
    va, raw = 0x1000, 0x400
    n = len(ids)
    root, names, langs = 0, 24, 24 + 16 + 8 * n
    leaves, data = langs + 24 * n, langs + 24 * n + 16 * n
    r = bytearray(struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 10, 0x80000000 | names))
    r += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, n)
    for i, k in enumerate(ids): r += struct.pack('<II', k, 0x80000000 | (langs + 24 * i))
    for i in range(n): r += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 1033, leaves + 16 * i)
    for i in range(n): r += struct.pack('<IIII', va + data + 20 * i, 20, 0, 0)
    for _ in range(n): r += struct.pack('<IIIII', word, 0x10000, 0, 1, 0)
    assert root == 0 and len(r) == data + 20 * n
    opt = bytearray(240 if plus else 224)
    struct.pack_into('<H', opt, 0, 0x20B if plus else 0x10B)
    struct.pack_into('<II', opt, (112 if plus else 96) + 16, va, len(r))
    h = bytearray(b'MZ' + bytes(0x3A) + struct.pack('<I', 0x80)).ljust(0x80, b'\0')
    h += b'PE\0\0' + struct.pack('<HHIIIHH', 0x8664 if plus else 0x14C, 1, 0, 0, 0, len(opt), 0x2022) + opt
    h += b'.rsrc\0\0\0' + struct.pack('<IIII', len(r), va, len(r), raw) + bytes(16)
    return bytes(h.ljust(raw, b'\0') + r)


class Source(unittest.TestCase):
    def test_the_same_shaders_as_the_hosts_loader(self):
        j = (SRC / 'LsfgDll.java').read_text(encoding='utf-8')
        h, c = ((REPO / 'dm/gfx/vk_android/lsfg' / n).read_text(encoding='utf-8') for n in ('lsfg.h', 'lsfg_dll.c'))
        self.assertIn('LSFG_SH_MIPMAPS = 255, LSFG_SH_GENERATE = 256, LSFG_NATIVE_FP16_OFFSET = 49, LSFG_NMODULES = 25', h)
        self.assertIn('for (uint32_t id = 280; id <= 302; id++)', c)
        self.assertIn('TWIN = 49', j); self.assertIn('WANTED = 25', j)
        self.assertIn('i == 255 || i == 256 || i >= 280 && i <= 302', j)
        self.assertEqual(len(IDS), 25)

    def test_known_places_first_and_checked_before_replacing(self):
        s = (SRC / 'Lsfg.java').read_text(encoding='utf-8')
        known = re.search(r'KNOWN = \{(.*?)\};', s).group(1)
        self.assertEqual(re.findall(r'"(/[^"]+)"', known), ['/Documents/Emulation/bios/Lossless.dll', '/Switch2/Lossless.dll', '/Download/Lossless.dll'])
        body = s[s.index('static LsfgDll.State replace('):s.index('private static String why(')]
        self.assertLess(body.index('LsfgDll.check(tmp)'), body.index('tmp.renameTo(to)'))
        self.assertNotIn('privateCopy(c).delete()', s)
        find = s[s.index('private static File find(Context c, boolean search, boolean again)'):s.index('static String install(')]
        self.assertLess(find.index('for (File f : places)'), find.index('LsfgDll.search('))   # the known places, an earlier copy, then the search
        self.assertLess(find.index('game_lossless_dll_the_copy_picked'), find.index('LsfgDll.search('))

    def test_a_picked_file_goes_first(self):   # until it is unusable or the player asks for the search again
        s, m = ((SRC / n).read_text(encoding='utf-8') for n in ('Lsfg.java', 'MainActivity.java'))
        find = s[s.index('private static File find(Context c, boolean search, boolean again)'):s.index('static String install(')]
        self.assertLess(find.index('if (picked(c))'), find.index('for (File f : places)'))
        self.assertLess(find.index('LsfgDll.checked(copy) == LsfgDll.State.OK) { none = passedOver = false;'), find.index('remove("lsfg_picked")'))
        install = s[s.index('static String install('):s.index('static String status(')]
        self.assertLess(install.index('if (s != LsfgDll.State.OK) return'), install.index('putBoolean("lsfg_picked", true)'))   # only a file that was taken
        again = s[s.index('static File searchAgain('):s.index('static File find(Context c, boolean search)')]
        self.assertLess(again.index('remove("lsfg_picked")'), again.index('find(c, true, true)'))
        self.assertIn('Lsfg.searchAgain(this)', m); self.assertIn('Lsfg.picked(this)', m)

    def test_a_failed_load_is_tried_again_when_switched_on_again(self):   # vka_framegen.c; what the GPU lacks stays final
        c = (REPO / 'dm/gfx/vk_android/vka_framegen.c').read_text(encoding='utf-8')
        load = c[c.index('static int load(void) {'):c.index('static void teardown(void) {')]
        self.assertIn('F.state < 0 && !F.final && F.tried != atomic_load(&g_on_gen)', load)
        self.assertLess(load.index('lsfg_modules_free(&F.mods)'), load.index('lsfg_dll_load('))
        self.assertIn('F.final = 1; unavailable("the GPU lacks %s", miss)', c); self.assertEqual(c.count('F.final = 1'), 1)

    def test_the_panel_says_why(self):
        s = (SRC / 'Lsfg.java').read_text(encoding='utf-8')
        c = (REPO / 'dm/gfx/vk_android/vka_framegen.c').read_text(encoding='utf-8')
        self.assertIn('s.startsWith("no Lossless.dll")', s); self.assertIn('unavailable("%s", "no Lossless.dll ', c)
        for why in ('the GPU lacks %s', 'no refresh left for a generated frame', 'waiting for a steady frame rate', 'runs under 10 frames a second', 'cannot be copied"'):
            self.assertIn(why, c)
        self.assertNotIn('atomic_store(&g_state, 2)', c)   # state 2 always comes with its reason

    def test_a_file_passed_over_is_not_called_missing(self):   # "put it in Switch2" for the unusable file that lies in Switch2
        s, m = ((SRC / n).read_text(encoding='utf-8') for n in ('Lsfg.java', 'MainActivity.java'))
        self.assertIn('dll != null || Lsfg.passedOver ? "" : Tx.s(R.string.game_put_dll_in_documents)', m)
        self.assertEqual(s.count('passedOver = !bad.isEmpty();'), 2)   # before the row's early return, and after the search
        self.assertLess(s.rindex('passedOver = !bad.isEmpty();'), s.index('copy.getPath(), why(had)'))
        en = (REPO / 'android/app/src/main/res/values/strings.xml').read_text(encoding='utf-8')
        self.assertIn('<string name="home_lossless_dll_missing">" · no usable Lossless.dll"</string>', en)

    def test_no_download_source_named(self):
        for f in (*(REPO / 'android/app/src/main/res').glob('values*/strings.xml'), SRC / 'Lsfg.java', SRC / 'LsfgDll.java'):
            for ln in f.read_text(encoding='utf-8').splitlines():
                if 'ossless' in ln: self.assertNotRegex(ln, r'https?://', f.name)


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class Jvm(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix='lsfgdll_'))
        r = subprocess.run(['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', str(cls.tmp / 'classes'), str(SRC / 'LsfgDll.java'), str(TEST)], capture_output=True, text=True)
        if r.returncode: raise AssertionError(r.stdout + r.stderr)

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def java(self, *a):
        r = subprocess.run(['java', '-cp', str(self.tmp / 'classes'), 'dev.nxnative.android.LsfgDllJvmTest', *map(str, a)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.split('\n')[:-1]

    def test_check(self):
        good = pe([i + 49 for i in IDS])
        files = {'good': (good, 'OK'), 'pe32': (pe([i + 49 for i in IDS], plus=False), 'OK'), 'more': (pe([1, 2, *(i + 49 for i in IDS), 900]), 'OK'),
                 'one_short': (pe([i + 49 for i in IDS[:-1]]), 'NO_SHADERS'), 'other_ids': (pe(IDS), 'NO_SHADERS'), 'dxbc': (pe([i + 49 for i in IDS], word=0x43425844), 'NOT_VULKAN'), 'dxbc_short': (pe([i + 49 for i in IDS[1:]], word=0x43425844), 'NO_SHADERS'),
                 'cut': (good[:-600], 'NO_SHADERS'), 'cut_early': (good[:0x90], 'NOT_DLL'), 'empty': (b'', 'NOT_DLL'), 'mz': (b'MZ', 'NOT_DLL'),
                 'zip': (b'PK\x03\x04' + bytes(200_000), 'NOT_DLL'), 'exe': (b'MZ' + bytes(200_000), 'NOT_DLL')}
        d = self.tmp / 'check'; d.mkdir()
        for k, (b, _) in files.items(): (d / k).write_bytes(b)
        self.assertEqual(self.java('check', *(d / k for k in files), d / 'none', d), [*(w for _, w in files.values()), 'MISSING', 'MISSING'])

    def test_search(self):
        s = self.tmp / 'storage'
        for p in ('Download/LOSSLESS.DLL', 'Download/other.dll', 'Download/Lossless Scaling/lossless.dll', 'Download/Games/Lossless.dll', 'Documents/lsfg/deep/Lossless.dll',
                  'Documents/Emulation/bios/Lossless.dll', 'lossless_scaling 3/Lossless.dll', 'Pictures/Lossless.dll'):
            (s / p).parent.mkdir(parents=True, exist_ok=True); (s / p).write_bytes(b'x')
        self.assertEqual(self.java('search', s), ['Download/LOSSLESS.DLL', 'Download/Lossless Scaling/lossless.dll', 'Documents/Emulation/bios/Lossless.dll', 'lossless_scaling 3/Lossless.dll'])
        self.assertEqual(self.java('search', s / 'nothing here'), [])


if __name__ == '__main__':
    unittest.main()
