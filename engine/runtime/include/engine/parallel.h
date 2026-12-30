#pragma once
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace engine {
// Runs job(0) to job(jobs - 1) in any order on several threads and waits for them all,
// leaving some processors for the game itself. Each is the fewest worth another thread.
void share_out(std::size_t jobs, std::size_t each, auto job) {
    std::atomic<std::size_t> next = 0;
    auto work                     = [&] {
        for (std::size_t i; (i = next++) < jobs;)
            job(i);
    };
    const auto helpers = std::min<std::size_t>(
        {jobs / each, 6, std::max(1u, std::thread::hardware_concurrency()) / 2});
    std::vector<std::jthread> crew;
    for (std::size_t i = 0; i < helpers; ++i)
        crew.emplace_back(work);
    work();
}
}  // namespace engine
