/* end-to-end AVX check (build: x86_64-w64-mingw32-clang -O2 -ffp-contract=off; convert with --arch arm64; expect PASS): asks cpuid/xgetbv the way real programs do, then runs AVX2/FMA/BMI2 kernels against plain C */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <cpuid.h>
#include <immintrin.h>
static int has_avx2(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 27)) || !(c & (1u << 28)) || !(c & (1u << 12))) return 0;
    unsigned lo, hi; __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0)); if ((lo & 6) != 6) return 0;
    __cpuid_count(7, 0, a, b, c, d); return (b & (1u << 5)) && (b & (1u << 8)) && (b & (1u << 3));
}
#define N 1000
static float xa[N], xb[N], ya[N], yb[N]; static int32_t ia[N], ib[N], ir1[N], ir2[N]; static uint8_t s1[N], s2[N];
__attribute__((target("avx2,fma,bmi,bmi2"))) static uint64_t vec(void) {
    __m256 k = _mm256_set1_ps(1.5f);
    for (int i = 0; i + 8 <= N; i += 8) _mm256_storeu_ps(ya + i, _mm256_fmadd_ps(_mm256_loadu_ps(xa + i), k, _mm256_loadu_ps(xb + i)));
    for (int i = 0; i + 8 <= N; i += 8) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(ia + i)), b = _mm256_loadu_si256((const __m256i *)(ib + i));
        __m256i r = _mm256_add_epi32(_mm256_mullo_epi32(a, b), _mm256_srlv_epi32(a, _mm256_and_si256(b, _mm256_set1_epi32(31))));
        r = _mm256_permutevar8x32_epi32(r, _mm256_setr_epi32(7, 6, 5, 4, 3, 2, 1, 0));
        r = _mm256_permute4x64_epi64(r, 0x4e); _mm256_storeu_si256((__m256i *)(ir1 + i), r);
    }
    for (int i = 0; i + 32 <= N; i += 32) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(s1 + i)), b = _mm256_loadu_si256((const __m256i *)(s2 + i));
        __m256i m = _mm256_max_epu8(_mm256_shuffle_epi8(a, b), _mm256_avg_epu8(a, b)); _mm256_storeu_si256((__m256i *)(s1 + i), m);
    }
    __m256i idx = _mm256_setr_epi32(0, 9, 18, 27, 36, 45, 54, 63); __m256i g = _mm256_i32gather_epi32(ia, idx, 4);
    int32_t gg[8]; _mm256_storeu_si256((__m256i *)gg, g);
    uint64_t h = 0; for (int i = 0; i < 8; i++) h = h * 31 + (uint32_t)gg[i];
    h ^= _pdep_u64(0x1234567, 0xf0f0f0f0f0f0ull) ^ _pext_u64(0xdeadbeefcafeull, 0xff00ff00ff0ull) ^ _bzhi_u64(~0ull, 37) ^ _andn_u64(h, 0xffff);
    _mm256_zeroupper(); return h;
}
static uint64_t ref(void) {
    for (int i = 0; i < N / 8 * 8; i++) yb[i] = fmaf(xa[i], 1.5f, xb[i]);
    for (int i = 0; i + 8 <= N; i += 8) {
        int32_t t[8]; for (int k = 0; k < 8; k++) t[k] = (int32_t)((uint32_t)ia[i + k] * (uint32_t)ib[i + k] + ((uint32_t)ia[i + k] >> (ib[i + k] & 31)));
        int32_t u[8]; for (int k = 0; k < 8; k++) u[k] = t[7 - k];
        for (int k = 0; k < 4; k++) { ir2[i + k] = u[4 + k]; ir2[i + 4 + k] = u[k]; }
    }
    uint64_t h = 0; for (int i = 0; i < 8; i++) h = h * 31 + (uint32_t)ia[9 * i];
    uint64_t pd = 0, m = 0xf0f0f0f0f0f0ull, v = 0x1234567; for (uint64_t bb = 1; m; bb <<= 1) { if (v & bb) pd |= m & -m; m &= m - 1; }
    uint64_t pe = 0; m = 0xff00ff00ff0ull; v = 0xdeadbeefcafeull; for (uint64_t bb = 1; m; bb <<= 1) { if (v & m & -m) pe |= bb; m &= m - 1; }
    h ^= pd ^ pe ^ ((1ull << 37) - 1) ^ (~h & 0xffff); return h;
}
int main(void) {
    uint32_t r = 12345; for (int i = 0; i < N; i++) { r = r * 1103515245u + 12345u; xa[i] = (float)(r >> 8) / 65536.0f - 100; r = r * 1103515245u + 12345u; xb[i] = (float)(r >> 9) / 4096.0f;
        r = r * 1103515245u + 12345u; ia[i] = (int32_t)r; r = r * 1103515245u + 12345u; ib[i] = (int32_t)r; s1[i] = (uint8_t)(r >> 3); s2[i] = (uint8_t)(r >> 11); }
    uint8_t s1c[N], s2c[N]; memcpy(s1c, s1, N); memcpy(s2c, s2, N);
    int avx = has_avx2(); printf("AVX2+FMA+BMI2 offered: %s\n", avx ? "yes" : "no");
    if (!avx) return 3;
    uint64_t hv = vec(), hr = ref(); int bad = 0;
    for (int i = 0; i < N / 8 * 8; i++) if (memcmp(&ya[i], &yb[i], 4)) { if (bad++ < 3) printf("fma %d: %a vs %a\n", i, ya[i], yb[i]); }
    for (int i = 0; i < N / 8 * 8; i++) if (ir1[i] != ir2[i]) { if (bad++ < 6) printf("int %d: %d vs %d\n", i, ir1[i], ir2[i]); }
    for (int i = 0; i + 32 <= N; i += 32) for (int k = 0; k < 32; k++) {
        uint8_t a = s1c[i + k], b = s2c[i + k]; uint8_t sh = (b & 0x80) ? 0 : s1c[i + (k & 16) + (b & 15)]; uint8_t av = (uint8_t)((a + b + 1) >> 1);
        uint8_t want = sh > av ? sh : av; if (s1[i + k] != want) { if (bad++ < 9) printf("byte %d: %u vs %u\n", i + k, s1[i + k], want); } }
    if (hv != hr) { bad++; printf("gather/bmi hash %llx vs %llx\n", (unsigned long long)hv, (unsigned long long)hr); }
    printf("%s (%d mismatches)\n", bad ? "FAIL" : "PASS", bad); return bad ? 1 : 0;
}
