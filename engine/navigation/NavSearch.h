#pragma once

// Searches on a NavGraph (engine/navigation/README.md "Searches"):
//
//   reachable()  Dijkstra with a budget: every node whose cheapest route from the origin costs at
//                most the budget, with that cost and the node it is reached from (the movement
//                area of a unit in its turn; a route to any of them needs no second search:
//                reachable_path()).
//   find_path()  A* between two nodes. Heuristic: the straight 3D distance times the graph's
//                smallest cost per metre (NavGraph::min_cost_per_metre) times the profile's
//                cost_scale. It never overestimates, also with edges cheaper than their length
//                (roads, special links); with costs equal to the distance it is the plain
//                Euclidean distance.
//
// Both follow directed edges only, use the edges the profile allows (edge_allowed), never enter a
// blocked node (kNodeBlocked; the origin may be blocked: the unit standing there), and enter a
// water node (kNodeWater) only with profile.swim. Ties are broken by node id: the same graph and
// query give the same route every time.
//
// Memory: a SearchScratch holds the per-node state (stamped, so it is not cleared between
// searches) and the heap. Once it and the result vectors have grown to the graph's size, a
// search allocates nothing.

#include <cstdint>
#include <vector>

#include "navigation/NavGraph.h"

namespace engine::nav {

struct SearchScratch {
    struct HeapEntry {
        float key = 0.0f;  // f = g + h (A*) or g (Dijkstra)
        std::uint32_t node = 0;
    };
    std::vector<float> cost;               // best known g per node (valid when open_stamp == generation)
    std::vector<std::uint32_t> previous;   // node it was reached from
    std::vector<std::uint32_t> open_stamp;
    std::vector<std::uint32_t> closed_stamp;
    std::vector<HeapEntry> heap;
    std::uint32_t generation = 0;

    // Sizes the arrays for `nodes` and starts a new search.
    void begin(std::uint32_t nodes);
};

bool find_path(const NavGraph& graph, NodeId from, NodeId to, const NavProfile& profile, SearchScratch& scratch,
               PathResult& out);

void reachable(const NavGraph& graph, NodeId from, float budget, const NavProfile& profile, SearchScratch& scratch,
               ReachableResult& out);

// The route from the area's origin to `target`, if the area holds it.
bool reachable_path(const ReachableResult& area, NodeId target, PathResult& out);

// Whether a search may step from a node onto `to` (blocked, water and removed nodes).
inline bool node_enterable(const NavGraph& graph, NodeId to, const NavProfile& profile) {
    const std::uint8_t f = graph.node(to).flags;
    if ((f & (kNodeBlocked | kNodeRemoved)) != 0) return false;
    return (f & kNodeWater) == 0 || profile.swim;
}

}  // namespace engine::nav
