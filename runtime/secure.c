// Memory operations on secrets, for std::security::SecureMemory. They live in C so each can use what the platform
// guarantees not to optimize away, instead of relying on how the Djinn optimizer treats a loop:
//
// - wiping goes through SecureZeroMemory (Windows) or explicit_bzero (glibc, bionic, BSDs), which exist exactly to
//   clear memory that is about to be freed; elsewhere a store through a volatile pointer;
// - after either, and around the comparison, an empty asm statement that takes the buffer and clobbers "memory": the
//   compiler must assume the asm reads every byte, so the zeros cannot be dropped as dead stores and the comparison
//   cannot be turned into an early exit;
// - both are noinline, so not even link-time optimization sees through the call into the caller's code.
#include "runtime_internal.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <strings.h>   // explicit_bzero on the BSDs (glibc has it in string.h too)
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define DJINN_SECRET_BARRIER(pointer) _ReadWriteBarrier()
#define DJINN_NOINLINE __declspec(noinline)
#else
#define DJINN_SECRET_BARRIER(pointer) __asm__ __volatile__("" : : "r"(pointer) : "memory")
#define DJINN_NOINLINE __attribute__((noinline))
#endif

DJINN_NOINLINE void __djinn_secure_zero(void* data, uint64_t length)
{
    if (data == NULL || length == 0)
    {
        return;
    }
#if defined(_WIN32)
    SecureZeroMemory(data, (size_t)length);
#elif defined(__GLIBC__) || defined(__OpenBSD__) || defined(__FreeBSD__) || defined(__NetBSD__)
    explicit_bzero(data, (size_t)length);
#else
    // Android (bionic's headers in the NDK do not declare explicit_bzero), musl, macOS: volatile stores, which the
    // compiler may not drop either, plus the barrier below.
    volatile unsigned char* bytes = (volatile unsigned char*)data;
    for (uint64_t i = 0; i < length; i++)
    {
        bytes[i] = 0;
    }
#endif
    DJINN_SECRET_BARRIER(data);
}

// 1 when 'received' holds the same bytes as 'expected', 0 otherwise, in a time that depends only on 'received_length'
// (which whoever sent it already knows): never on the secret's bytes, its length, or where the two differ.
//
// The loop always runs over all of 'received'. Past the end of 'expected' it keeps reading byte 0 of it (the index is
// masked, not branched on), and a length mismatch is folded into the result arithmetically. Lengths must be below
// 2^63. The accumulator is volatile and the barriers hide the buffers from the optimizer, so no branch on a partial
// result can be introduced.
DJINN_NOINLINE int32_t __djinn_secure_equal(const void* expected, uint64_t expected_length, const void* received,
                                            uint64_t received_length)
{
    static const unsigned char empty = 0;
    // Chosen once, before the loop: reading from 'empty' when there is no expected byte at all.
    const volatile unsigned char* e = (const volatile unsigned char*)(expected_length != 0 ? expected : &empty);
    const volatile unsigned char* r = (const volatile unsigned char*)received;
    volatile unsigned char difference = 0;
    DJINN_SECRET_BARRIER(expected);
    DJINN_SECRET_BARRIER(received);
    for (uint64_t i = 0; i < received_length; i++)
    {
        uint64_t inside = (i - expected_length) >> 63;     // 1 while i < expected_length, else 0
        uint64_t index = i * inside;                        // past the end of 'expected': byte 0
        difference |= (unsigned char)(e[index] ^ r[i]);
    }
    DJINN_SECRET_BARRIER(received);
    uint64_t length_mismatch = expected_length ^ received_length;
    uint64_t mismatch = ((length_mismatch | (0 - length_mismatch)) >> 63) | (uint64_t)difference;
    // Branch-free 0/1: (m - 1) >> 63 is 1 only when m was 0 (m is at most 255 | 1 here).
    return (int32_t)(((mismatch - 1u) >> 63) & 1u);
}
