// Minimal checks for the unit tests, no dependency
#pragma once
#include <cstdio>

extern int failures;

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
      failures++; \
    } \
  } while (0)
