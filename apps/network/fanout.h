#pragma once
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace experiment {
// A synchronous, fixed set of senders. The caller is sender zero and owns
// receive processing. Every task is finished before the borrowed frame expires.
class Fanout {
public:
    explicit Fanout(unsigned count) {
        try {
            for (unsigned i = 1; i < count; ++i)
                workers_.emplace_back([this, i] { worker(i); });
        } catch (...) {
            stop();
            throw;
        }
    }
    ~Fanout() { stop(); }

    void run(const std::function<void(unsigned)>& send) {
        if (workers_.empty()) return send(0);
        {
            std::lock_guard lock(mutex_);
            error_   = nullptr;
            send_    = &send;
            pending_ = workers_.size();
            ++generation_;
        }
        start_.notify_all();
        invoke(0);
        std::unique_lock lock(mutex_);
        done_.wait(lock, [&] { return !pending_; });
        send_ = nullptr;
        if (error_) std::rethrow_exception(error_);
    }

private:
    void invoke(unsigned index) {
        try {
            (*send_)(index);
        } catch (...) {
            std::lock_guard lock(mutex_);
            if (!error_) error_ = std::current_exception();
        }
    }

    void worker(unsigned index) {
        std::size_t seen = 0;
        std::unique_lock lock(mutex_);
        for (;;) {
            start_.wait(lock, [&] { return stopping_ || seen != generation_; });
            if (stopping_) return;
            seen = generation_;
            lock.unlock();
            invoke(index);
            lock.lock();
            if (!--pending_) done_.notify_one();
        }
    }

    void stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        start_.notify_all();
        for (auto& thread : workers_)
            thread.join();
    }

    std::mutex mutex_;
    std::condition_variable start_, done_;
    std::size_t generation_{}, pending_{};
    bool stopping_{};
    std::exception_ptr error_;
    const std::function<void(unsigned)>* send_{};
    std::vector<std::thread> workers_;
};
}  // namespace experiment
