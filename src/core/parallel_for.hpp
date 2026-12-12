#pragma once
// Small work-sharing parallel loop for independent per-tile brush work.
//
// Tiles are independent: each owns its pixel storage, per-dab randomness is
// resolved before stamping, and the undo callback runs serially beforehand.
// Splitting by tile therefore keeps results bit-identical to the serial loop
// while using every hardware thread. Threads are only spawned when the work
// plausibly pays for setup (a 2000px graphite dab is ~300ms serial across
// ~100 tiles; a 40px dab is tens of microseconds across one).
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace canvas {

template <typename Fn>
void parallelForTiles(std::size_t count, Fn&& fn) {
    if (count == 0) return;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t workers = std::min<std::size_t>(static_cast<std::size_t>(hw), count);
    if (workers <= 1 || count < 8) {
        for (std::size_t i = 0; i < count; ++i) fn(i);
        return;
    }

    std::atomic<std::size_t> next{0};
    auto body = [&]() {
        for (;;) {
            const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) return;
            fn(i);
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(workers - 1);
    for (std::size_t w = 1; w < workers; ++w) threads.emplace_back(body);
    body();
    for (auto& t : threads) t.join();
}

} // namespace canvas
