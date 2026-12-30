#pragma once
#include "engine/surface.h"

namespace engine::planet {
enum class TreeKind { pine, broadleaf, acacia, tropical };
struct Tree {
    Tile site;  // Stable identity within the generated planet
    Point foot;
    TreeKind kind;
    double height, radius;  // Meters to the crown and radius of the trunk
    std::uint32_t variation;
    double trunk_height() const { return height * (kind == TreeKind::pine ? .85 : .58); }
};

// One candidate per site. Query up to four levels of sites at once. Grouping
// sites differently for rendering and collision never changes the result.
int tree_level(const Surface& surface);
std::vector<Tree> trees(const Surface& surface, Tile tile);
}  // namespace engine::planet
