#include "navigation/NavSearch.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::nav {
namespace {

// Min-heap order: smaller key first, then smaller node id (deterministic ties).
struct HeapOrder {
    bool operator()(const SearchScratch::HeapEntry& a, const SearchScratch::HeapEntry& b) const {
        if (a.key != b.key) return a.key > b.key;
        return a.node > b.node;
    }
};

void push(SearchScratch& s, float key, std::uint32_t node) {
    s.heap.push_back({key, node});
    std::push_heap(s.heap.begin(), s.heap.end(), HeapOrder{});
}

SearchScratch::HeapEntry pop(SearchScratch& s) {
    std::pop_heap(s.heap.begin(), s.heap.end(), HeapOrder{});
    const SearchScratch::HeapEntry e = s.heap.back();
    s.heap.pop_back();
    return e;
}

}  // namespace

void SearchScratch::begin(std::uint32_t nodes) {
    if (cost.size() < nodes) {
        cost.resize(nodes);
        previous.resize(nodes);
        open_stamp.resize(nodes, 0);
        closed_stamp.resize(nodes, 0);
    }
    heap.clear();
    // The heap holds stale entries too (lazy deletion): room for a few per node, once.
    if (heap.capacity() < std::size_t{nodes} * 2) heap.reserve(std::size_t{nodes} * 2);
    if (++generation == 0) {  // wrapped: forget every stamp
        std::fill(open_stamp.begin(), open_stamp.end(), 0u);
        std::fill(closed_stamp.begin(), closed_stamp.end(), 0u);
        generation = 1;
    }
}

bool find_path(const NavGraph& graph, NodeId from, NodeId to, const NavProfile& profile, SearchScratch& s,
               PathResult& out) {
    out.clear();
    if (!graph.valid(from) || !graph.valid(to)) return false;
    if (from == to) {
        out.nodes.push_back(from);
        out.found = true;
        return true;
    }
    if (!node_enterable(graph, to, profile)) return false;
    const float scale = profile.cost_scale > 0.0f ? profile.cost_scale : 1.0f;
    const float h_scale = graph.min_cost_per_metre() * scale;
    const std::span<const NavNode> nodes = graph.nodes();
    const glm::vec3 goal = nodes[to.value].position;
    const auto h = [&](std::uint32_t n) { return glm::distance(nodes[n].position, goal) * h_scale; };

    s.begin(graph.capacity());
    const std::uint32_t gen = s.generation;
    s.cost[from.value] = 0.0f;
    s.previous[from.value] = NodeId::kInvalid;
    s.open_stamp[from.value] = gen;
    push(s, h(from.value), from.value);
    while (!s.heap.empty()) {
        const SearchScratch::HeapEntry top = pop(s);
        const std::uint32_t n = top.node;
        if (s.closed_stamp[n] == gen) continue;  // a stale entry
        s.closed_stamp[n] = gen;
        if (n == to.value) break;
        const float g = s.cost[n];
        for (const NavEdge& e : graph.edges(NodeId{n})) {
            const std::uint32_t m = e.to.value;
            if (s.closed_stamp[m] == gen || !edge_allowed(profile, e) || !node_enterable(graph, e.to, profile)) continue;
            const float ng = g + e.cost * scale;
            if (s.open_stamp[m] == gen && !(ng < s.cost[m])) continue;
            s.open_stamp[m] = gen;
            s.cost[m] = ng;
            s.previous[m] = n;
            push(s, ng + h(m), m);
        }
    }
    if (s.closed_stamp[to.value] != gen) return false;
    out.cost = s.cost[to.value];
    for (std::uint32_t n = to.value; n != NodeId::kInvalid; n = s.previous[n]) out.nodes.push_back(NodeId{n});
    std::reverse(out.nodes.begin(), out.nodes.end());
    out.found = true;
    return true;
}

void reachable(const NavGraph& graph, NodeId from, float budget, const NavProfile& profile, SearchScratch& s,
               ReachableResult& out) {
    out.clear();
    out.origin = from;
    out.budget = budget;
    if (!graph.valid(from) || !(budget >= 0.0f)) return;
    const float scale = profile.cost_scale > 0.0f ? profile.cost_scale : 1.0f;
    s.begin(graph.capacity());
    const std::uint32_t gen = s.generation;
    s.cost[from.value] = 0.0f;
    s.previous[from.value] = NodeId::kInvalid;
    s.open_stamp[from.value] = gen;
    push(s, 0.0f, from.value);
    while (!s.heap.empty()) {
        const SearchScratch::HeapEntry top = pop(s);
        const std::uint32_t n = top.node;
        if (s.closed_stamp[n] == gen) continue;
        s.closed_stamp[n] = gen;
        const float g = s.cost[n];
        out.nodes.push_back({NodeId{n}, NodeId{s.previous[n]}, g});
        for (const NavEdge& e : graph.edges(NodeId{n})) {
            const std::uint32_t m = e.to.value;
            if (s.closed_stamp[m] == gen || !edge_allowed(profile, e) || !node_enterable(graph, e.to, profile)) continue;
            const float ng = g + e.cost * scale;
            if (ng > budget) continue;
            if (s.open_stamp[m] == gen && !(ng < s.cost[m])) continue;
            s.open_stamp[m] = gen;
            s.cost[m] = ng;
            s.previous[m] = n;
            push(s, ng, m);
        }
    }
    out.by_node.resize(out.nodes.size());
    for (std::uint32_t i = 0; i < out.by_node.size(); ++i) out.by_node[i] = i;
    std::sort(out.by_node.begin(), out.by_node.end(),
              [&](std::uint32_t a, std::uint32_t b) { return out.nodes[a].node < out.nodes[b].node; });
}

bool reachable_path(const ReachableResult& area, NodeId target, PathResult& out) {
    out.clear();
    const auto find = [&](NodeId n) -> const ReachableNode* {
        const auto it = std::lower_bound(area.by_node.begin(), area.by_node.end(), n,
                                         [&](std::uint32_t i, NodeId v) { return area.nodes[i].node < v; });
        return it != area.by_node.end() && area.nodes[*it].node == n ? &area.nodes[*it] : nullptr;
    };
    const ReachableNode* at = find(target);
    if (at == nullptr) return false;
    out.cost = at->cost;
    while (at != nullptr) {
        out.nodes.push_back(at->node);
        at = at->previous.valid() ? find(at->previous) : nullptr;
    }
    std::reverse(out.nodes.begin(), out.nodes.end());
    out.found = true;
    return true;
}

}  // namespace engine::nav
