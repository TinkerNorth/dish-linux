// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/Gf256.h"

#include "core/Bits.h"

#include <atomic>
#include <cstring>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

namespace dish::screen::gf256 {

namespace {

constexpr std::size_t kLaneBytes = 16;
constexpr std::size_t kAvx2LaneBytes = 32;
constexpr std::size_t kNibbleValues = 16;

// factor * n and factor * (n << 4) for every nibble n: a product is the sum of
// the two halves.
struct NibbleProducts {
    alignas(kAvx2LaneBytes) std::array<std::uint8_t, kNibbleValues> low{};
    alignas(kAvx2LaneBytes) std::array<std::uint8_t, kNibbleValues> high{};
};

constexpr std::array<NibbleProducts, kFieldSize> makeNibbleProducts() noexcept {
    std::array<NibbleProducts, kFieldSize> all{};
    for (std::size_t factor = 0; factor < kFieldSize; ++factor) {
        const auto f = static_cast<std::uint8_t>(factor);
        for (std::size_t n = 0; n < kNibbleValues; ++n) {
            all[factor].low[n] = mul(f, static_cast<std::uint8_t>(n));
            all[factor].high[n] = mul(f, static_cast<std::uint8_t>(n << 4U));
        }
    }
    return all;
}

constexpr std::array<NibbleProducts, kFieldSize> kProducts = makeNibbleProducts();

void xorTailBytes(std::uint8_t* target, const std::uint8_t* source, std::size_t from,
                  std::size_t len) noexcept {
    std::size_t i = from;
    for (; i + sizeof(std::uint64_t) <= len; i += sizeof(std::uint64_t)) {
        std::uint64_t a = 0U;
        std::uint64_t b = 0U;
        std::memcpy(&a, target + i, sizeof(a));
        std::memcpy(&b, source + i, sizeof(b));
        a ^= b;
        std::memcpy(target + i, &a, sizeof(a));
    }
    for (; i < len; ++i) { target[i] = static_cast<std::uint8_t>(target[i] ^ source[i]); }
}

void addScaledBytes(std::uint8_t* target, const std::uint8_t* source, const NibbleProducts& p,
                    std::size_t from, std::size_t len) noexcept {
    for (std::size_t i = from; i < len; ++i) {
        const std::uint8_t in = source[i];
        const std::uint32_t mixed = bits::u32(target[i]) ^ bits::u32(p.low[bits::lowNibble(in)]) ^
                                    bits::u32(p.high[bits::highNibble(in)]);
        target[i] = bits::lowByte(mixed);
    }
}

#if defined(__aarch64__) && defined(__ARM_NEON)
constexpr const char* kActiveKernelName = "neon64";

void addXorSimd(std::uint8_t* target, const std::uint8_t* source, std::size_t len) noexcept {
    std::size_t i = 0;
    for (; i + (kLaneBytes * 4U) <= len; i += kLaneBytes * 4U) {
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), vld1q_u8(source + i)));
        vst1q_u8(target + i + 16, veorq_u8(vld1q_u8(target + i + 16), vld1q_u8(source + i + 16)));
        vst1q_u8(target + i + 32, veorq_u8(vld1q_u8(target + i + 32), vld1q_u8(source + i + 32)));
        vst1q_u8(target + i + 48, veorq_u8(vld1q_u8(target + i + 48), vld1q_u8(source + i + 48)));
    }
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), vld1q_u8(source + i)));
    }
    xorTailBytes(target, source, i, len);
}

void addScaledDispatch(std::uint8_t* target, const std::uint8_t* source, const NibbleProducts& p,
                       std::size_t len) noexcept {
    const uint8x16_t low = vld1q_u8(p.low.data());
    const uint8x16_t high = vld1q_u8(p.high.data());
    const uint8x16_t nibble = vdupq_n_u8(0x0FU);
    std::size_t i = 0;
    for (; i + (kLaneBytes * 4U) <= len; i += kLaneBytes * 4U) {
        const uint8x16_t in0 = vld1q_u8(source + i);
        const uint8x16_t in1 = vld1q_u8(source + i + 16);
        const uint8x16_t in2 = vld1q_u8(source + i + 32);
        const uint8x16_t in3 = vld1q_u8(source + i + 48);
        const uint8x16_t p0 =
            veorq_u8(vqtbl1q_u8(low, vandq_u8(in0, nibble)), vqtbl1q_u8(high, vshrq_n_u8(in0, 4)));
        const uint8x16_t p1 =
            veorq_u8(vqtbl1q_u8(low, vandq_u8(in1, nibble)), vqtbl1q_u8(high, vshrq_n_u8(in1, 4)));
        const uint8x16_t p2 =
            veorq_u8(vqtbl1q_u8(low, vandq_u8(in2, nibble)), vqtbl1q_u8(high, vshrq_n_u8(in2, 4)));
        const uint8x16_t p3 =
            veorq_u8(vqtbl1q_u8(low, vandq_u8(in3, nibble)), vqtbl1q_u8(high, vshrq_n_u8(in3, 4)));
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), p0));
        vst1q_u8(target + i + 16, veorq_u8(vld1q_u8(target + i + 16), p1));
        vst1q_u8(target + i + 32, veorq_u8(vld1q_u8(target + i + 32), p2));
        vst1q_u8(target + i + 48, veorq_u8(vld1q_u8(target + i + 48), p3));
    }
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        const uint8x16_t in = vld1q_u8(source + i);
        const uint8x16_t product =
            veorq_u8(vqtbl1q_u8(low, vandq_u8(in, nibble)), vqtbl1q_u8(high, vshrq_n_u8(in, 4)));
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), product));
    }
    addScaledBytes(target, source, p, i, len);
}

const char* activeKernelName() noexcept { return kActiveKernelName; }

#elif defined(__ARM_NEON)
constexpr const char* kActiveKernelName = "neon32";

void addXorSimd(std::uint8_t* target, const std::uint8_t* source, std::size_t len) noexcept {
    std::size_t i = 0;
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), vld1q_u8(source + i)));
    }
    xorTailBytes(target, source, i, len);
}

void addScaledDispatch(std::uint8_t* target, const std::uint8_t* source, const NibbleProducts& p,
                       std::size_t len) noexcept {
    const uint8x8x2_t low = {{vld1_u8(p.low.data()), vld1_u8(p.low.data() + 8)}};
    const uint8x8x2_t high = {{vld1_u8(p.high.data()), vld1_u8(p.high.data() + 8)}};
    const uint8x8_t nibble = vdup_n_u8(0x0FU);
    std::size_t i = 0;
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        const uint8x16_t in = vld1q_u8(source + i);
        const uint8x8_t first = vget_low_u8(in);
        const uint8x8_t second = vget_high_u8(in);
        const uint8x8_t a =
            veor_u8(vtbl2_u8(low, vand_u8(first, nibble)), vtbl2_u8(high, vshr_n_u8(first, 4)));
        const uint8x8_t b =
            veor_u8(vtbl2_u8(low, vand_u8(second, nibble)), vtbl2_u8(high, vshr_n_u8(second, 4)));
        vst1q_u8(target + i, veorq_u8(vld1q_u8(target + i), vcombine_u8(a, b)));
    }
    addScaledBytes(target, source, p, i, len);
}

const char* activeKernelName() noexcept { return kActiveKernelName; }

#elif (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))

enum class X86SimdLevel : std::uint8_t { Portable = 0, Ssse3 = 1, Avx2 = 2 };

X86SimdLevel detectX86Simd() noexcept {
    __builtin_cpu_init();
    if (static_cast<bool>(__builtin_cpu_supports("avx2"))) { return X86SimdLevel::Avx2; }
    if (static_cast<bool>(__builtin_cpu_supports("ssse3"))) { return X86SimdLevel::Ssse3; }
    return X86SimdLevel::Portable;
}

X86SimdLevel x86SimdLevel() noexcept {
    static const X86SimdLevel kLevel = detectX86Simd();
    return kLevel;
}

__attribute__((target("ssse3"))) void addXorSsse3(std::uint8_t* target, const std::uint8_t* source,
                                                  std::size_t len) noexcept {
    std::size_t i = 0;
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(target + i));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(target + i), _mm_xor_si128(a, b));
    }
    xorTailBytes(target, source, i, len);
}

__attribute__((target("avx2"))) void addXorAvx2(std::uint8_t* target, const std::uint8_t* source,
                                                std::size_t len) noexcept {
    std::size_t i = 0;
    for (; i + kAvx2LaneBytes <= len; i += kAvx2LaneBytes) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(target + i));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(source + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(target + i), _mm256_xor_si256(a, b));
    }
    _mm256_zeroupper();
    xorTailBytes(target, source, i, len);
}

__attribute__((target("ssse3"))) void addScaledSsse3(std::uint8_t* target,
                                                     const std::uint8_t* source,
                                                     const NibbleProducts& p,
                                                     std::size_t len) noexcept {
    const __m128i low = _mm_load_si128(reinterpret_cast<const __m128i*>(p.low.data()));
    const __m128i high = _mm_load_si128(reinterpret_cast<const __m128i*>(p.high.data()));
    const __m128i nibble = _mm_set1_epi8(0x0F);
    std::size_t i = 0;
    for (; i + kLaneBytes <= len; i += kLaneBytes) {
        const __m128i in = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + i));
        const __m128i upper = _mm_and_si128(_mm_srli_epi64(in, 4), nibble);
        const __m128i product = _mm_xor_si128(_mm_shuffle_epi8(low, _mm_and_si128(in, nibble)),
                                              _mm_shuffle_epi8(high, upper));
        auto* out = reinterpret_cast<__m128i*>(target + i);
        _mm_storeu_si128(out, _mm_xor_si128(_mm_loadu_si128(out), product));
    }
    addScaledBytes(target, source, p, i, len);
}

__attribute__((target("avx2"))) void addScaledAvx2(std::uint8_t* target, const std::uint8_t* source,
                                                   const NibbleProducts& p,
                                                   std::size_t len) noexcept {
    const __m128i low128 = _mm_load_si128(reinterpret_cast<const __m128i*>(p.low.data()));
    const __m128i high128 = _mm_load_si128(reinterpret_cast<const __m128i*>(p.high.data()));
    const __m256i low = _mm256_broadcastsi128_si256(low128);
    const __m256i high = _mm256_broadcastsi128_si256(high128);
    const __m256i nibble = _mm256_set1_epi8(0x0F);
    std::size_t i = 0;
    for (; i + kAvx2LaneBytes <= len; i += kAvx2LaneBytes) {
        const __m256i in = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(source + i));
        const __m256i upper = _mm256_and_si256(_mm256_srli_epi64(in, 4), nibble);
        const __m256i product =
            _mm256_xor_si256(_mm256_shuffle_epi8(low, _mm256_and_si256(in, nibble)),
                             _mm256_shuffle_epi8(high, upper));
        auto* out = reinterpret_cast<__m256i*>(target + i);
        _mm256_storeu_si256(out, _mm256_xor_si256(_mm256_loadu_si256(out), product));
    }
    if (i + kLaneBytes <= len) {
        const __m128i nibble128 = _mm_set1_epi8(0x0F);
        const __m128i in = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + i));
        const __m128i upper = _mm_and_si128(_mm_srli_epi64(in, 4), nibble128);
        const __m128i product =
            _mm_xor_si128(_mm_shuffle_epi8(low128, _mm_and_si128(in, nibble128)),
                          _mm_shuffle_epi8(high128, upper));
        auto* out = reinterpret_cast<__m128i*>(target + i);
        _mm_storeu_si128(out, _mm_xor_si128(_mm_loadu_si128(out), product));
        i += kLaneBytes;
    }
    _mm256_zeroupper();
    addScaledBytes(target, source, p, i, len);
}

void addXorSimd(std::uint8_t* target, const std::uint8_t* source, std::size_t len) noexcept {
    switch (x86SimdLevel()) {
    case X86SimdLevel::Avx2:
        addXorAvx2(target, source, len);
        return;
    case X86SimdLevel::Ssse3:
        addXorSsse3(target, source, len);
        return;
    case X86SimdLevel::Portable:
        xorTailBytes(target, source, 0U, len);
        return;
    }
}

void addScaledDispatch(std::uint8_t* target, const std::uint8_t* source, const NibbleProducts& p,
                       std::size_t len) noexcept {
    switch (x86SimdLevel()) {
    case X86SimdLevel::Avx2:
        addScaledAvx2(target, source, p, len);
        return;
    case X86SimdLevel::Ssse3:
        addScaledSsse3(target, source, p, len);
        return;
    case X86SimdLevel::Portable:
        addScaledBytes(target, source, p, 0U, len);
        return;
    }
}

const char* activeKernelName() noexcept {
    switch (x86SimdLevel()) {
    case X86SimdLevel::Avx2:
        return "avx2";
    case X86SimdLevel::Ssse3:
        return "ssse3";
    case X86SimdLevel::Portable:
        return "portable";
    }
    return "portable";
}

#else
void addXorSimd(std::uint8_t* target, const std::uint8_t* source, std::size_t len) noexcept {
    xorTailBytes(target, source, 0U, len);
}

void addScaledDispatch(std::uint8_t* target, const std::uint8_t* source, const NibbleProducts& p,
                       std::size_t len) noexcept {
    addScaledBytes(target, source, p, 0U, len);
}

const char* activeKernelName() noexcept { return "portable"; }
#endif

} // namespace

void addScaled(std::uint8_t* target, const std::uint8_t* source, std::uint8_t factor,
               std::size_t len) noexcept {
    if (factor == 0U || len == 0U) { return; }
    if (factor == 1U) {
        addXorSimd(target, source, len);
        return;
    }
    addScaledDispatch(target, source, kProducts[factor], len);
}

void addScaledPortable(std::uint8_t* target, const std::uint8_t* source, std::uint8_t factor,
                       std::size_t len) noexcept {
    if (factor == 0U || len == 0U) { return; }
    addScaledBytes(target, source, kProducts[factor], 0U, len);
}

const char* kernelName() noexcept { return activeKernelName(); }

} // namespace dish::screen::gf256
