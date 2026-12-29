"""The shader preparation screen (android/README.md, "Preparing shaders at the start"; PrepareScreen.java with android/app/src/jvmtest's PrepareScreenJvmTest): the host's status
"<done> <total> <seconds left>", its words, and the wiring from the host's boot hold (vka_pso.c, DM_VK_PREPARE) to the screen; the in-game panel's Stop, which has the host save the
shaders before the process ends. The JVM part is skipped without a JDK. The host's rules: dm/host/tests/t_android_prep.c."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
J = REPO / 'android/app/src/main/java/dev/nxnative/android'
SRC, WORDS = J / 'PrepareScreen.java', J / 'Words.java'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/PrepareScreenJvmTest.java'


def read(p): return (REPO / p).read_text(encoding='utf-8')


class Wiring(unittest.TestCase):
    def test_status_and_skip_reach_the_launcher(self):
        pso, launch, native = read('dm/gfx/vk_android/vka_pso.c'), read('android/app/src/main/cpp/nxlaunch.c'), (J / 'Native.java').read_text(encoding='utf-8')
        for f in ('nxhost_pso_holding', 'nxhost_pso_prepare_status', 'nxhost_pso_prepare_skip'):
            self.assertRegex(pso, r'__attribute__\(\(visibility\("default"\)\)\) \w+ ' + f + r'\(')   # the host exports only what says so
            self.assertIn('#pragma weak ' + f, launch)   # an older host without them still loads
        self.assertIn('Native_prepareStatus', launch); self.assertIn('native String prepareStatus()', native)
        self.assertIn('Native_prepareSkip', launch); self.assertIn('native void prepareSkip()', native)

    def test_the_hold_runs_before_the_first_submission(self):
        self.assertIn('void mtl_prepare(void) { if (vka_init()) vka_pso_prepare(); }', read('dm/gfx/vk_android/vka_exec.c'))
        nvn = read('dm/gfx/nvn/hle_nvn.c')
        a = nvn.index('NVN(nvnQueueSubmitCommands, void')
        self.assertLess(nvn.index('mtl_prepare();', a), nvn.index('gfx_enter();', a))   # outside the graphics gate: going to the background does not wait for the hold
        self.assertIn('mtl_resume();', nvn)   # and the pipeline threads go on at the return: the submission that would wake them waits for them

    def test_the_screen_comes_with_the_start_and_with_a_recreated_one(self):
        g = (J / 'GameActivity.java').read_text(encoding='utf-8')
        self.assertEqual(len(re.findall(r'layerStart\(\);\s+prepareStart\(\);', g)), 2)
        self.assertEqual(g.count('&& !preparing()'), 2)   # no pause on a return meanwhile: at the return, and at a recreated screen's attach

    def test_stop_saves_the_shaders_first(self):
        g, p = (J / 'GameActivity.java').read_text(encoding='utf-8'), (J / 'SidePanel.java').read_text(encoding='utf-8')
        body = g[g.index('void stopGame() {'):g.index('private boolean stopping;')]
        self.assertLess(body.index('Native.lifecycle(1);'), body.rindex('killProcess'))
        self.assertIn('stopGame()', p)
        ex = read('dm/gfx/vk_android/vka_exec.c')
        self.assertIn('void mtl_drain(void) { vka_pso_pause(1); vka_pso_save(1);', ex)   # what the suspend saves


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class Screen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix='preparescreen_'))
        subprocess.run(['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', str(cls.tmp / 'classes'), str(WORDS), str(SRC), str(TEST)], check=True, capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def java(self, *a):
        r = subprocess.run(['java', '-Dstdout.encoding=UTF-8', '-cp', str(self.tmp / 'classes'), 'dev.nxnative.android.PrepareScreenJvmTest', *a], capture_output=True, text=True, encoding='utf-8')
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.rstrip('\n').split('\n')

    def test_numbers_and_words(self):
        self.assertEqual(self.java('show', '0 3429 -1', '1208 3429 87', '3000 3429 91', '3400 3429 5', '3428 3429 1', '3429 3429 0', '1714 3429 240', '10 20 12'),
                         ['0|3429|0.00|false|0 of 3,429|Working out the time left…',
                          '1208|3429|0.35|false|1,208 of 3,429|About 90 s left',
                          '3000|3429|0.87|false|3,000 of 3,429|About 2 min left',
                          '3400|3429|0.99|false|3,400 of 3,429|Almost done',
                          '3428|3429|1.00|false|3,428 of 3,429|Almost done',
                          '3429|3429|1.00|true|3,429 of 3,429|Starting the game…',
                          '1714|3429|0.50|false|1,714 of 3,429|About 4 min left',
                          '10|20|0.50|false|10 of 20|About 15 s left'])

    def test_nothing_to_show(self):
        self.assertEqual(self.java('show', '', ' ', '-', '5', '1 2', 'a b c', '1 0 3', '-1 5 3', '1 2 3 4'), ['null'] * 9)
        self.assertEqual(self.java('show', '7 5 -9'), ['5|5|1.00|true|5 of 5|Starting the game…'])   # numbers that cannot be are bounded

    def test_over(self):
        self.assertEqual(self.java('over', '-', '', '1 2 3', '0 0 0'), ['true', 'false', 'false', 'false'])


if __name__ == '__main__':
    unittest.main()
