#pragma once
#include <cstdio>

inline int failures = 0;
#define CHECK(x) ((x) ? void() : (void) (++failures, printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x)))

inline int Report(const char* name)
{
    printf("%s: %s\n", name, failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
