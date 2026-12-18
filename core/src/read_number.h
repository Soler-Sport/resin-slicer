// Numbers of text model files, many times faster than strtod and the streams, and the same in every locale.
#pragma once

#include <charconv>
#include <cstdlib>
#include <string>
#include <system_error>

namespace rs {

// Reads the number at p after spaces and a plus; returns where it ends, or p with v = 0 when there is none.
template <typename T>
const char* readNumber(const char* p, const char* end, T& v) {
  v = 0;
  const char* q = p;
  while (q < end && (*q == ' ' || (*q >= '\t' && *q <= '\r'))) ++q;
  if (q < end && *q == '+') ++q;
  const std::from_chars_result r = std::from_chars(q, end, v);
  if (r.ec == std::errc::invalid_argument) return p;
  if (r.ec == std::errc::result_out_of_range) v = static_cast<T>(std::strtod(std::string(q, r.ptr).c_str(), nullptr));
  return r.ptr;
}

}  // namespace rs
