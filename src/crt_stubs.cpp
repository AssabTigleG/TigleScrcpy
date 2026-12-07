#include <stddef.h>

extern "C" {
int _fltused = 1;
void* __cdecl memset(void* dst, int val, size_t count);
void* __cdecl memcpy(void* dst, const void* src, size_t count);
int   __cdecl memcmp(const void* lhs, const void* rhs, size_t count);
}

#pragma function(memset, memcpy, memcmp)

extern "C" void* __cdecl memset(void* dst, int val, size_t count) {
    unsigned char* d = static_cast<unsigned char*>(dst);
    unsigned char v = static_cast<unsigned char>(val);
    while (count--) {
        *d++ = v;
    }
    return dst;
}

extern "C" void* __cdecl memcpy(void* dst, const void* src, size_t count) {
    unsigned char* d = static_cast<unsigned char*>(dst);
    const unsigned char* s = static_cast<const unsigned char*>(src);
    while (count--) {
        *d++ = *s++;
    }
    return dst;
}

extern "C" int __cdecl memcmp(const void* lhs, const void* rhs, size_t count) {
    const unsigned char* a = static_cast<const unsigned char*>(lhs);
    const unsigned char* b = static_cast<const unsigned char*>(rhs);
    while (count--) {
        if (*a != *b) {
            return (*a < *b) ? -1 : 1;
        }
        ++a;
        ++b;
    }
    return 0;
}
