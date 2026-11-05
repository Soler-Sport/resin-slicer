// Running work on all processor cores. A short job stays on the calling thread: starting threads costs more than
// it saves there.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace rs {

namespace parallel_detail {
inline std::atomic<int>& limit() {
  static std::atomic<int> value{0};
  return value;
}
}  // namespace parallel_detail

// How many threads the heavy stages may use: all cores unless setMaxThreads limited it (0 = all again).
inline int maxThreads() {
  const int all = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
  const int limit = parallel_detail::limit();
  return limit > 0 ? std::min(limit, all) : all;
}
inline void setMaxThreads(int n) { parallel_detail::limit() = n; }

// Calls fn(worker) once for every worker in [0, count) at the same time. An exception of a worker comes out here,
// after all of them have ended.
template <typename F>
void runWorkers(int count, F&& fn) {
  if (count <= 1) {
    fn(0);
    return;
  }
  std::exception_ptr failure;
  std::mutex mu;
  auto guarded = [&](int w) {
    try {
      fn(w);
    } catch (...) {
      std::lock_guard<std::mutex> lock(mu);
      if (!failure) failure = std::current_exception();
    }
  };
  std::vector<std::thread> pool;
  pool.reserve(static_cast<size_t>(count) - 1);
  for (int w = 1; w < count; ++w) pool.emplace_back(guarded, w);
  guarded(0);
  for (std::thread& t : pool) t.join();
  if (failure) std::rethrow_exception(failure);
}

// Covers [0, n) with calls fn(begin, end) from several threads. A thread takes the next piece when it is free, so
// uneven work still spreads evenly. With fewer than 2 * grain items everything runs on the calling thread.
template <typename F>
void parallelFor(size_t n, size_t grain, F&& fn) {
  if (n == 0) return;
  grain = std::max<size_t>(grain, 1);
  const size_t wanted = n / grain;
  const int workers = static_cast<int>(std::min<size_t>(static_cast<size_t>(maxThreads()), std::max<size_t>(wanted, 1)));
  if (workers <= 1) {
    fn(size_t{0}, n);
    return;
  }
  const size_t piece = std::max(grain / 4 + 1, n / (static_cast<size_t>(workers) * 16) + 1);
  std::atomic<size_t> next{0};
  runWorkers(workers, [&](int) {
    for (;;) {
      const size_t begin = next.fetch_add(piece);
      if (begin >= n) return;
      fn(begin, std::min(n, begin + piece));
    }
  });
}

// Sorts on all cores: the pieces first, then merging them in pairs. Give a comparison that orders all elements
// strictly, and the result does not depend on the number of threads.
template <typename T, typename Less>
void parallelSort(std::vector<T>& v, Less less) {
  constexpr size_t kAlone = 100000;
  int pieces = 1;
  while (pieces * 2 <= maxThreads() && v.size() / static_cast<size_t>(pieces * 2) >= kAlone / 2) pieces *= 2;
  if (pieces == 1) {
    std::sort(v.begin(), v.end(), less);
    return;
  }
  const auto bound = [&](int i) {
    return v.begin() + static_cast<std::ptrdiff_t>(v.size() * static_cast<size_t>(i) / static_cast<size_t>(pieces));
  };
  runWorkers(pieces, [&](int w) { std::sort(bound(w), bound(w + 1), less); });
  for (int width = 1; width < pieces; width *= 2)
    runWorkers(pieces / (width * 2), [&](int w) {
      const int first = w * width * 2;
      std::inplace_merge(bound(first), bound(first + width), bound(first + width * 2), less);
    });
}

}  // namespace rs
