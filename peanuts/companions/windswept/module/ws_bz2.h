// SPDX-License-Identifier: GPL-3.0-or-later
// A small bzip2 decoder (one stream, no randomised blocks), for GameMaker's "2zoq" texture pages:
// the game's QOI image compressed with bzip2. Written from the format; no third-party code.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ws {

class Bz2 {
public:
    // Appends the decoded bytes of one bzip2 stream to out. False on any malformed input.
    static bool Decode(const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
        Bz2 d(in, n);
        return d.Run(out);
    }

private:
    static constexpr int32_t kRandNums[512] = {
        619,720,127,481,931,816,813,233,566,247,985,724,205,454,863,491,
        741,242,949,214,733,859,335,708,621,574,73,654,730,472,419,436,
        278,496,867,210,399,680,480,51,878,465,811,169,869,675,611,697,
        867,561,862,687,507,283,482,129,807,591,733,623,150,238,59,379,
        684,877,625,169,643,105,170,607,520,932,727,476,693,425,174,647,
        73,122,335,530,442,853,695,249,445,515,909,545,703,919,874,474,
        882,500,594,612,641,801,220,162,819,984,589,513,495,799,161,604,
        958,533,221,400,386,867,600,782,382,596,414,171,516,375,682,485,
        911,276,98,553,163,354,666,933,424,341,533,870,227,730,475,186,
        263,647,537,686,600,224,469,68,770,919,190,373,294,822,808,206,
        184,943,795,384,383,461,404,758,839,887,715,67,618,276,204,918,
        873,777,604,560,951,160,578,722,79,804,96,409,713,940,652,934,
        970,447,318,353,859,672,112,785,645,863,803,350,139,93,354,99,
        820,908,609,772,154,274,580,184,79,626,630,742,653,282,762,623,
        680,81,927,626,789,125,411,521,938,300,821,78,343,175,128,250,
        170,774,972,275,999,639,495,78,352,126,857,956,358,619,580,124,
        737,594,701,612,669,112,134,694,363,992,809,743,168,974,944,375,
        748,52,600,747,642,182,862,81,344,805,988,739,511,655,814,334,
        249,515,897,955,664,981,649,113,974,459,893,228,433,837,553,268,
        926,240,102,654,459,51,686,754,806,760,493,403,415,394,687,700,
        946,670,656,610,738,392,760,799,887,653,978,321,576,617,626,502,
        894,679,243,440,680,879,194,572,640,724,926,56,204,700,707,151,
        457,449,797,195,791,558,945,679,297,59,87,824,713,663,412,693,
        342,606,134,108,571,364,631,212,174,643,304,329,343,97,430,751,
        497,314,983,374,822,928,140,206,73,263,980,736,876,478,430,305,
        170,514,364,692,829,82,855,953,676,246,369,970,294,750,807,827,
        150,790,288,923,804,378,215,828,592,281,565,555,710,82,896,831,
        547,261,524,462,293,465,502,56,661,821,976,991,658,869,905,758,
        745,193,768,550,608,933,378,286,215,979,792,961,61,688,793,644,
        986,403,106,366,905,644,372,567,466,434,645,210,389,550,919,135,
        780,773,635,389,707,100,626,958,165,504,920,176,193,713,857,265,
        203,50,668,108,645,990,626,197,510,357,358,850,858,364,936,638};
    const uint8_t* p_; size_t n_; size_t bit_ = 0;
    Bz2(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    bool Bits(int k, uint32_t& v) {
        v = 0;
        for (int i = 0; i < k; i++) {
            if ((bit_ >> 3) >= n_) return false;
            v = (v << 1) | ((p_[bit_ >> 3] >> (7 - (bit_ & 7))) & 1u);
            bit_++;
        }
        return true;
    }
    bool Bit(uint32_t& v) { return Bits(1, v); }

    bool Run(std::vector<uint8_t>& out) {
        uint32_t v;
        if (!Bits(24, v) || v != 0x425A68u) return false;  // "BZh"
        if (!Bits(8, v) || v < '1' || v > '9') return false;
        const size_t max_block = (v - '0') * 100000u;
        std::vector<uint32_t> tt(max_block);
        for (;;) {
            uint32_t hi, lo;
            if (!Bits(24, hi) || !Bits(24, lo)) return false;
            if (hi == 0x177245u && lo == 0x385090u) return true;  // end of stream
            if (hi != 0x314159u || lo != 0x265359u) return false;
            uint32_t crc, rnd, orig;
            if (!Bits(32, crc) || !Bit(rnd) || !Bits(24, orig)) return false;
            if (!Block(orig, rnd != 0, tt, max_block, out)) return false;
        }
    }

    bool Block(uint32_t orig, bool rnd, std::vector<uint32_t>& tt, size_t max_block, std::vector<uint8_t>& out) {
        uint32_t v, used16;
        uint8_t seq[256]; int n_in_use = 0;
        if (!Bits(16, used16)) return false;
        for (int i = 0; i < 16; i++) {
            if (!(used16 & (0x8000u >> i))) continue;
            uint32_t m; if (!Bits(16, m)) return false;
            for (int j = 0; j < 16; j++) if (m & (0x8000u >> j)) seq[n_in_use++] = (uint8_t)(i * 16 + j);
        }
        if (n_in_use == 0) return false;
        const int alpha = n_in_use + 2;
        uint32_t n_groups, n_sel;
        if (!Bits(3, n_groups) || n_groups < 2 || n_groups > 6) return false;
        if (!Bits(15, n_sel) || n_sel == 0) return false;
        std::vector<uint8_t> sel(n_sel);
        uint8_t mtf_g[6] = {0, 1, 2, 3, 4, 5};
        for (uint32_t i = 0; i < n_sel; i++) {
            uint32_t j = 0;
            for (;;) { if (!Bit(v)) return false; if (!v) break; if (++j >= n_groups) return false; }
            uint8_t t = mtf_g[j];
            for (; j > 0; j--) mtf_g[j] = mtf_g[j - 1];
            mtf_g[0] = t; sel[i] = t;
        }
        // Code lengths, then canonical decode tables per group.
        int len[6][258];
        int32_t limit[6][21], base[6][21], perm[6][258], minlen[6];
        for (uint32_t g = 0; g < n_groups; g++) {
            uint32_t cur; if (!Bits(5, cur)) return false;
            for (int s = 0; s < alpha; s++) {
                for (;;) {
                    if (cur < 1 || cur > 20) return false;
                    if (!Bit(v)) return false;
                    if (!v) break;
                    if (!Bit(v)) return false;
                    cur += v ? -1 : 1;
                }
                len[g][s] = (int)cur;
            }
            int mn = 32, mx = 0;
            for (int s = 0; s < alpha; s++) { if (len[g][s] < mn) mn = len[g][s]; if (len[g][s] > mx) mx = len[g][s]; }
            minlen[g] = mn;
            int pp = 0;
            for (int l = mn; l <= mx; l++) for (int s = 0; s < alpha; s++) if (len[g][s] == l) perm[g][pp++] = s;
            int32_t cnt[22] = {0};
            for (int s = 0; s < alpha; s++) cnt[len[g][s]]++;
            int32_t code = 0, idx = 0;
            for (int l = 0; l <= 20; l++) { limit[g][l] = -1; base[g][l] = 0; }
            for (int l = mn; l <= mx; l++) {
                base[g][l] = idx - code;       // perm index = code + base
                code += cnt[l]; idx += cnt[l];
                limit[g][l] = code - 1;
                code <<= 1;
            }
        }
        // Huffman -> MTF/RLE2 -> byte counts.
        uint8_t mtf[256]; for (int i = 0; i < 256; i++) mtf[i] = (uint8_t)i;
        uint32_t counts[256] = {0};
        size_t nblock = 0; uint32_t group_left = 0, gi = 0, g = 0;
        uint32_t run = 0, run_bit = 1;
        auto flush_run = [&]() -> bool {
            if (!run) return true;
            uint8_t b = seq[mtf[0]];
            if (nblock + run > max_block) return false;
            counts[b] += run;
            for (uint32_t k = 0; k < run; k++) tt[nblock++] = b;
            run = 0; run_bit = 1; return true;
        };
        for (;;) {
            if (group_left == 0) { if (gi >= n_sel) return false; g = sel[gi++]; group_left = 50; }
            group_left--;
            int l = minlen[g]; uint32_t code;
            if (!Bits(l, code)) return false;
            while (l <= 20 && (int32_t)code > limit[g][l]) { if (!Bit(v)) return false; code = (code << 1) | v; l++; }
            if (l > 20) return false;
            int sym = perm[g][code + base[g][l]];
            if (sym <= 1) {  // RUNA / RUNB
                run += (sym + 1) * run_bit; run_bit <<= 1;
                if (run > max_block) return false;
                continue;
            }
            if (!flush_run()) return false;
            if (sym == alpha - 1) break;  // end of block
            int k = sym - 1; uint8_t t = mtf[k];
            for (; k > 0; k--) mtf[k] = mtf[k - 1];
            mtf[0] = t;
            uint8_t b = seq[t];
            if (nblock >= max_block) return false;
            counts[b]++; tt[nblock++] = b;
        }
        if (orig >= nblock) return false;
        // Inverse BWT.
        uint32_t cf[256], sum = 0;
        for (int i = 0; i < 256; i++) { cf[i] = sum; sum += counts[i]; }
        for (size_t i = 0; i < nblock; i++) { uint8_t b = (uint8_t)(tt[i] & 0xff); tt[cf[b]++] |= (uint32_t)(i << 8); }
        uint32_t pos = tt[orig] >> 8;
        int last = -1, same = 0;
        int32_t r_left = 0; uint32_t r_pos = 0;
        for (size_t i = 0; i < nblock; i++) {
            uint32_t e = tt[pos]; uint8_t b = (uint8_t)(e & 0xff); pos = e >> 8;
            if (rnd) {
                if (r_left == 0) { r_left = kRandNums[r_pos]; r_pos = (r_pos + 1) & 511u; }
                r_left--;
                if (r_left == 1) b ^= 1u;
            }
            if (same == 4) {  // RLE1: a run of four is followed by its extra count
                out.insert(out.end(), b, (uint8_t)last);
                same = 0; last = -1; continue;
            }
            out.push_back(b);
            if (b == last) same++; else { same = 1; last = b; }
        }
        return true;
    }
};

} // namespace ws
