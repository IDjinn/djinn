// Memory operations on secrets, for std::hashing (Hash.wipe, Hash.same_bytes). They live in C so each can use what
// the platform guarantees not to optimize away, instead of relying on how the Djinn optimizer treats a loop:
//
// - wiping goes through SecureZeroMemory (Windows) or explicit_bzero (glibc, bionic, BSDs), which exist exactly to
//   clear memory that is about to be freed; elsewhere a store through a volatile pointer;
// - after either, and around the comparison, an empty asm statement that takes the buffer and clobbers "memory": the
//   compiler must assume the asm reads every byte, so the zeros cannot be dropped as dead stores and the comparison
//   cannot be turned into an early exit.
#include "runtime_internal.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define DJINN_SECRET_BARRIER(pointer) _ReadWriteBarrier()
#else
#define DJINN_SECRET_BARRIER(pointer) __asm__ __volatile__("" : : "r"(pointer) : "memory")
#endif

void __djinn_secure_zero(void* data, uint64_t length)
{
    if (data == NULL || length == 0)
    {
        return;
    }
#if defined(_WIN32)
    SecureZeroMemory(data, (size_t)length);
#elif defined(__GLIBC__) || defined(__BIONIC__) || defined(__OpenBSD__) || defined(__FreeBSD__) || defined(__NetBSD__)
    explicit_bzero(data, (size_t)length);
#else
    volatile unsigned char* bytes = (volatile unsigned char*)data;
    for (uint64_t i = 0; i < length; i++)
    {
        bytes[i] = 0;
    }
#endif
    DJINN_SECRET_BARRIER(data);
}

// 1 when both buffers hold the same bytes, 0 otherwise. Every byte is read whatever the content: the time depends only
// on 'length'. The accumulator is volatile and the barrier hides the buffers' contents from the optimizer, so no
// branch on a partial result can be introduced.
int32_t __djinn_secure_equal(const void* left, const void* right, uint64_t length)
{
    const volatile unsigned char* a = (const volatile unsigned char*)left;
    const volatile unsigned char* b = (const volatile unsigned char*)right;
    volatile unsigned char difference = 0;
    DJINN_SECRET_BARRIER(left);
    DJINN_SECRET_BARRIER(right);
    for (uint64_t i = 0; i < length; i++)
    {
        difference |= (unsigned char)(a[i] ^ b[i]);
    }
    DJINN_SECRET_BARRIER(left);
    // Branch-free 0/1 from the accumulated difference: (d - 1) >> 8 is all ones only when d was 0.
    uint32_t d = (uint32_t)difference;
    return (int32_t)(((d - 1u) >> 8) & 1u);
}
