#pragma once
#include <atomic>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

#include "engine/surface.h"

namespace planet_view {
// A finished planet and its surface.
struct World {
    World(engine::planet::Planet finished, const engine::planet::Grid& cells)
        : planet(std::move(finished)), grid(cells), surface(planet, grid) {}
    World(const World&) = delete;

    engine::planet::Planet planet;
    const engine::planet::Grid& grid;
    engine::planet::Surface surface;
};

// Builds one planet at a time off the main thread. A new request replaces the
// one in progress without making the caller wait for it to stop.
class Generator {
public:
    explicit Generator(int level) : level_(level) {}
    ~Generator() {
        cancel_ = true;
        if (thread_.joinable()) thread_.join();
    }
    Generator(const Generator&)            = delete;
    Generator& operator=(const Generator&) = delete;

    // The grid is built by the first job and may be read once a planet has arrived.
    const engine::planet::Grid& grid() const { return *grid_; }
    bool busy() const { return running_ || next_; }
    float progress() const { return next_ ? 0.f : progress_.load(); }

    void start(engine::planet::Settings settings) {
        settings.level = level_;
        next_          = settings;
        cancel_        = true;
        launch();
    }
    // Rebuild from a complete snapshot without regenerating the base terrain.
    void restore(engine::planet::Planet snapshot) {
        if (busy() || snapshot.settings.level != level_)
            throw std::runtime_error("Cannot restore this grid");
        next_ = snapshot.settings;
        launch(std::move(snapshot));
    }
    // Call every frame. Null until the newest requested planet is ready.
    std::unique_ptr<World> take() {
        launch();
        if (next_) return {};
        const std::lock_guard lock(mutex_);
        return std::move(result_);
    }

private:
    // Begins the waiting request once the previous job has stopped.
    void launch(engine::planet::Planet snapshot = {}) {
        if (!next_ || running_) return;
        if (thread_.joinable()) thread_.join();
        result_.reset();
        const auto settings = *std::exchange(next_, std::nullopt);
        cancel_             = false;
        running_            = true;
        progress_           = 0;
        thread_             = std::thread([this, settings, planet = std::move(snapshot)]() mutable {
            try {
                if (!grid_) grid_ = std::make_unique<engine::planet::Grid>(level_);
                if (planet.height.empty())
                    planet = engine::planet::generate(settings, *grid_, [this](double share) {
                        progress_ = float(share);
                        return !cancel_;
                    });
                if (!planet.height.empty()) {
                    auto world = std::make_unique<World>(std::move(planet), *grid_);
                    const std::lock_guard lock(mutex_);
                    result_ = std::move(world);
                }
            } catch (const std::exception& e) {
                std::cerr << "Cannot build planet: " << e.what() << '\n';
            }
            running_ = false;
        });
    }
    int level_;
    std::optional<engine::planet::Settings> next_;
    std::unique_ptr<engine::planet::Grid> grid_;
    std::unique_ptr<World> result_;
    std::mutex mutex_;
    std::atomic<bool> cancel_{}, running_{};
    std::atomic<float> progress_{};
    std::thread thread_;
};
}  // namespace planet_view
