#ifndef SIMD_UTILS_H
#define SIMD_UTILS_H

/**
 * SIMD优化工具头文件
 *
 * 提供编译时SIMD特性检测和跨平台SIMD抽象
 * 支持AVX2/SSE2指令集，自动回退到标量实现
 */

#include <stdint.h>

// 编译时SIMD特性检测
#if defined(__AVX2__)
  #define CPPACL_SIMD_AVX2 1
  #include <immintrin.h>  // AVX2 intrinsics
#elif defined(__SSE2__)
  #define CPPACL_SIMD_SSE2 1
  #include <emmintrin.h>  // SSE2 intrinsics
  #ifdef __SSE4_1__
    #include <smmintrin.h>  // SSE4.1 for _mm_extract_epi64
  #endif
#endif

// SIMD启用标志（可通过编译选项禁用）
#ifndef CPPACL_ENABLE_SIMD
  #if defined(CPPACL_SIMD_AVX2) || defined(CPPACL_SIMD_SSE2)
    #define CPPACL_ENABLE_SIMD 1
  #else
    #define CPPACL_ENABLE_SIMD 0
  #endif
#endif

// 内存对齐宏
#define SIMD_ALIGN_16 __attribute__((aligned(16)))
#define SIMD_ALIGN_32 __attribute__((aligned(32)))

// 强制内联宏（用于SIMD函数）
#define SIMD_INLINE static inline __attribute__((always_inline))

// SIMD特性检测宏（用于调试）
#if CPPACL_ENABLE_SIMD
  #if defined(CPPACL_SIMD_AVX2)
    #define CPPACL_SIMD_NAME "AVX2"
    #define CPPACL_SIMD_WIDTH 256
  #elif defined(CPPACL_SIMD_SSE2)
    #define CPPACL_SIMD_NAME "SSE2"
    #define CPPACL_SIMD_WIDTH 128
  #endif
#else
  #define CPPACL_SIMD_NAME "Scalar"
  #define CPPACL_SIMD_WIDTH 64
#endif

// SSE2路径的兼容性宏（如果没有SSE4.1，提供回退实现）
#if defined(CPPACL_SIMD_SSE2) && !defined(__SSE4_1__)
// SSE2没有_mm_extract_epi64，需要手动实现
SIMD_INLINE uint64_t sse2_extract_epi64(__m128i vec, int index) {
    uint64_t result[2] SIMD_ALIGN_16;
    _mm_store_si128((__m128i*)result, vec);
    return result[index];
}
#define _mm_extract_epi64(vec, index) sse2_extract_epi64(vec, index)
#endif

#endif // SIMD_UTILS_H
