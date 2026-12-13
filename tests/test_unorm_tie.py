"""8-bit UNORM halfway constants (vka_shader.c unorm_tie_rtne, profile key unorm_tie_rtne): the real pass, built from the source, on small pixel shaders.

prep_words runs it for every module of a pixel shader; the outputs a caller retypes for an integer target (raw_locs) keep their bits.
"""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'engine/gfx/vk_android/vka_shader.c'

OpEntryPoint, OpTypeFloat, OpConstant, OpVariable, OpStore, OpDecorate, OpFAdd = 15, 22, 43, 59, 62, 71, 129
Fragment, Vertex, Output, Location = 4, 0, 3, 30
F32, VAR0, VAR1, HALF0, HALF1, ODD, SHARED, SUM, FN = 1, 3, 4, 5, 6, 7, 8, 9, 10


def ins(op, *words):
    return [op | (len(words) + 1) << 16, *words]


def fbits(v):
    return struct.unpack('<I', struct.pack('<f', v))[0]


def shader(model=Fragment):
    """Two outputs (locations 0 and 1). 66.5 / 255 stored into each, 67.5 / 255 (odd: left) into 0, and 66.5 / 255 also added to something (not only stored: left)."""
    w = [0x07230203, 0x00010000, 0, 20, 0]
    w += ins(OpEntryPoint, model, FN, 0x6d)
    w += ins(OpDecorate, VAR0, Location, 0) + ins(OpDecorate, VAR1, Location, 1)
    w += ins(OpTypeFloat, F32, 32)
    w += ins(OpConstant, F32, HALF0, fbits(66.5 / 255)) + ins(OpConstant, F32, HALF1, fbits(66.5 / 255))
    w += ins(OpConstant, F32, ODD, fbits(67.5 / 255)) + ins(OpConstant, F32, SHARED, fbits(66.5 / 255))
    w += ins(OpVariable, 2, VAR0, Output) + ins(OpVariable, 2, VAR1, Output)
    w += ins(OpStore, VAR0, HALF0) + ins(OpStore, VAR1, HALF1) + ins(OpStore, VAR0, ODD)
    w += ins(OpStore, VAR1, SHARED) + ins(OpFAdd, F32, SUM, SHARED, SHARED)
    return w


def constants(words):
    out, i = {}, 5
    while i < len(words):
        op, n = words[i] & 0xffff, words[i] >> 16
        if op == OpConstant:
            out[words[i + 2]] = words[i + 3]
        i += n
    return out


@unittest.skipUnless(shutil.which('cc'), 'no C compiler')
class UnormTie(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='unorm-tie-')
        cls.root = Path(cls.temp.name)
        src = SRC.read_text(encoding='utf-8')
        begin = src.index('#ifndef DM_GAME_UNORM_TIE_RTNE')
        body = src[src.index('static int unorm_tie_rtne(uint32_t *w, size_t nw, uint32_t raw_locs) {', begin):]
        body = body[:body.index('\n}\n') + 3]
        harness = cls.root / 'tie.c'
        harness.write_text('''#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int VKA_ENV(const char *name, int dflt) { const char *v = getenv(name); return v && *v ? atoi(v) : dflt; }
#define VLOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\\n', stderr))
''' + src[begin:src.index('static int unorm_tie_rtne(uint32_t *w, size_t nw, uint32_t raw_locs) {', begin)] + body + '''
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    FILE *f = fopen(argv[1], "rb"); uint32_t w[256]; size_t nw = fread(w, 4, 256, f); fclose(f);
    printf("%d\\n", unorm_tie_rtne(w, nw, (uint32_t)strtoul(argv[3], NULL, 0)));
    f = fopen(argv[2], "wb"); fwrite(w, 4, nw, f); fclose(f); return 0;
}
''')
        cls.exe = cls.root / 'tie'
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', str(harness), '-o', str(cls.exe), '-lm'], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_pass(self, words, raw_locs=0, on='1'):
        case = Path(tempfile.mkdtemp(dir=self.root))
        (case / 'in.spv').write_bytes(struct.pack('<%dI' % len(words), *words))
        env = dict(os.environ, DM_VK_UNORM_TIE=on)
        r = subprocess.run([str(self.exe), str(case / 'in.spv'), str(case / 'out.spv'), hex(raw_locs)], capture_output=True, text=True, env=env, check=True)
        out = (case / 'out.spv').read_bytes()
        return int(r.stdout), constants(list(struct.unpack('<%dI' % (len(out) // 4), out)))

    def test_halfway_constants_stored_into_outputs_round_to_even(self):
        n, c = self.run_pass(shader())
        self.assertEqual(n, 2)
        self.assertEqual(c[HALF0], fbits(66 / 255))
        self.assertEqual(c[HALF1], fbits(66 / 255))
        self.assertEqual(c[ODD], fbits(67.5 / 255))       # n odd: both roundings already agree
        self.assertEqual(c[SHARED], fbits(66.5 / 255))    # also read by an add: not only an output's value

    def test_outputs_retyped_for_an_integer_target_keep_their_bits(self):
        n, c = self.run_pass(shader(), raw_locs=1 << 1)
        self.assertEqual(n, 1)
        self.assertEqual(c[HALF0], fbits(66 / 255))
        self.assertEqual(c[HALF1], fbits(66.5 / 255))     # location 1 goes to an integer target as raw bits

    def test_off_and_other_stages_are_left_alone(self):
        self.assertEqual(self.run_pass(shader(), on='0'), (0, constants(shader())))
        self.assertEqual(self.run_pass(shader(Vertex)), (0, constants(shader(Vertex))))

    def test_every_pixel_module_gets_it_through_prep_words(self):
        src = SRC.read_text(encoding='utf-8')
        prep = src[src.index('static void prep_words_raw('):]
        prep = prep[:prep.index('\n}\n')]
        self.assertIn('if (e->stage == DMSH_VK_STAGE_FS) unorm_tie_rtne(*w, *nb / 4, raw_locs);', prep)
        self.assertEqual(src.count('unorm_tie_rtne(*w'), 1)   # nowhere else, so no module gets it twice
        fout = src[src.index('VkShaderModule vka_shader_fout_module('):]
        self.assertIn('prep_words_raw(s->e, s->key, &w, &nb, umask | smask)', fout[:fout.index('\n}\n')])
        tex = src[src.index('VkShaderModule vka_shader_tex_module('):]
        self.assertIn('prep_words_raw(s->e, s->key, &w, &nb, k.fout_u | k.fout_s)', tex[:tex.index('\n}\n')])


if __name__ == '__main__':
    unittest.main()
