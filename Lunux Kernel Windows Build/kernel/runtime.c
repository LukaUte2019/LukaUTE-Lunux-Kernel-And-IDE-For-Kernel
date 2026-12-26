#include <stddef.h>
#include <stdint.h>

/* Minimal freestanding C runtime primitives. Volatile byte accesses prevent
 * the compiler from folding these implementations back into libc calls. */
void *memset(void *dest, int value, size_t count)
{
    volatile unsigned char *out = (volatile unsigned char *)dest;
    unsigned char byte = (unsigned char)value;
    for (size_t i = 0; i < count; ++i) {
        out[i] = byte;
    }
    return dest;
}

void *memcpy(void *dest, const void *src, size_t count)
{
    volatile unsigned char *out = (volatile unsigned char *)dest;
    const volatile unsigned char *in =
        (const volatile unsigned char *)src;
    for (size_t i = 0; i < count; ++i) {
        out[i] = in[i];
    }
    return dest;
}

void *memmove(void *dest, const void *src, size_t count)
{
    volatile unsigned char *out = (volatile unsigned char *)dest;
    const volatile unsigned char *in =
        (const volatile unsigned char *)src;

    if ((uintptr_t)out <= (uintptr_t)in) {
        for (size_t i = 0; i < count; ++i) {
            out[i] = in[i];
        }
    } else {
        for (size_t i = count; i != 0; --i) {
            out[i - 1] = in[i - 1];
        }
    }
    return dest;
}

int memcmp(const void *left, const void *right, size_t count)
{
    const volatile unsigned char *a =
        (const volatile unsigned char *)left;
    const volatile unsigned char *b =
        (const volatile unsigned char *)right;
    for (size_t i = 0; i < count; ++i) {
        if (a[i] != b[i]) {
            return (int)a[i] - (int)b[i];
        }
    }
    return 0;
}
