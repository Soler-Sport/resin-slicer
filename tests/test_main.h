// Tiny test harness: TEST(name) { CHECK(cond); } registered at static-init time.
#pragma once

#include <cstdio>
#include <vector>

struct TestCase {
  const char* name;
  void (*fn)();
};

inline std::vector<TestCase>& testRegistry() {
  static std::vector<TestCase> r;
  return r;
}
inline int& testFailures() {
  static int f = 0;
  return f;
}
struct TestReg {
  TestReg(const char* n, void (*f)()) { testRegistry().push_back({n, f}); }
};

#define TEST(name)                      \
  static void name();                   \
  static TestReg reg_##name(#name, name); \
  static void name()

#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      std::printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);    \
      ++testFailures();                                                \
    }                                                                  \
  } while (0)
