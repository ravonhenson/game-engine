#include <fstream>
#include <iostream>

#include "island/storage.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)
int main() {
    using namespace island;
    World a, b;
    CHECK(a.set_water(1.125f));
    CHECK(a.generate({.seed = 38, .erosion = 18}));
    CHECK(a.sculpt(0, 0, 1.5f, 2));
    auto s = a.sites()[0];
    s.x    = 1.125f;
    CHECK(a.update(s));
    a.step();
    b.step();
    constexpr auto file = "island-test.world";
    CHECK(save(a, file) && load(b, file));
    CHECK(a.tick() == 1 && b.tick() == 0);
    CHECK(b.sites() == a.sites() && b.terrain().settings() == a.terrain().settings() &&
          b.water() == a.water());
    CHECK(b.terrain().edits() == a.terrain().edits() &&
          b.terrain().height(0, 0) == a.terrain().height(0, 0));
    auto previous = b.sites();
    auto revision = b.revision();
    b.step();
    for (auto bad :
         {"island 2", "island 1 terrain 1 1 0.1 3 0 sites 2 1 0 0 1 1 1 1 0 1 0 1 1 offsets 0",
          "island 1 terrain 1 1 0.1 3 0 sites 0 offsets 1 -1 2",
          "island 1 terrain 1 1 0.1 3 0 sites 0 offsets 1 0 12",
          "island 1 terrain 1 1 0.1 3 0 sites 0 offsets 0 junk",
          "island 1 terrain 1 1 0.1 3 0 sites 1 1 3 0 0 1 1 offsets 0"}) {
        std::ofstream(file) << bad;
        CHECK(!load(b, file) && b.sites() == previous &&
              b.terrain().edits() == a.terrain().edits() && b.revision() == revision &&
              b.tick() == 1);
    }
    std::filesystem::remove(file);
}
