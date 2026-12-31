#pragma once

// The navigation graph (engine/navigation/README.md): nodes and directed edges, independent of how
// they were made (generated from the collision geometry, or waypoints) and of the searches that
// run on it (NavSearch.h).
//
// Storage: a vector of nodes and, per node, a vector of its outgoing edges sorted by target id.
// Removing a node marks it removed (kNodeRemoved) and drops its edges; its id is not reused, so
// ids handed to scripts stay meaningful while the graph lives. README "Storage" has the measured
// memory and why it is not a compressed (CSR) layout.
//
// Threading: not thread-safe; one thread at a time (the main thread). Searches only read it.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "navigation/NavTypes.h"

namespace engine::nav {

class NavGraph {
public:
    void clear();
    void reserve(std::size_t nodes);

    NodeId add_node(const NavNode& node);
    // Marks the node removed and drops every edge from it and into it. Removing several at once
    // with remove_nodes() scans the edges once.
    void remove_node(NodeId id);
    void remove_nodes(std::span<const NodeId> ids);
    // Exists and is not removed.
    bool valid(NodeId id) const { return id.value < nodes_.size() && (nodes_[id.value].flags & kNodeRemoved) == 0; }

    // One directed edge. An edge from -> edge.to that already exists is replaced. False for an
    // invalid node, a self edge or a negative cost.
    bool add_edge(NodeId from, const NavEdge& edge);
    // One edge a -> b, and b -> a when `bidirectional`, with the desc's costs (negative = the
    // distance). `distance` < 0: the straight distance between the nodes.
    bool connect(NodeId a, NodeId b, const EdgeDesc& desc, bool bidirectional, float distance = -1.0f);
    bool remove_edge(NodeId from, NodeId to);
    const NavEdge* find_edge(NodeId from, NodeId to) const;
    // Drops the outgoing edges of `id` that `keep(id, edge)` does not accept.
    template <typename Keep>
    void keep_edges_if(NodeId id, Keep&& keep);

    const NavNode& node(NodeId id) const { return nodes_[id.value]; }
    void set_flag(NodeId id, std::uint8_t flag, bool on);
    void set_position(NodeId id, const glm::vec3& p) { nodes_[id.value].position = p; }
    // Every node ever added, removed ones included (check kNodeRemoved); index = id.
    std::span<const NavNode> nodes() const { return nodes_; }
    std::span<const NavEdge> edges(NodeId from) const { return edges_[from.value]; }

    std::uint32_t capacity() const { return static_cast<std::uint32_t>(nodes_.size()); }
    std::size_t node_count() const { return live_nodes_; }
    std::size_t edge_count() const { return edge_count_; }
    // The smallest cost per metre of straight distance between the ends of any edge added so far
    // (1 for a graph without edges). A* multiplies its distance heuristic by it, so the heuristic
    // never overestimates, even with paths cheaper than their length or long special links.
    // Removing edges never raises it (it stays a lower bound).
    float min_cost_per_metre() const { return min_cost_per_metre_ < 1.0e30f ? min_cost_per_metre_ : 1.0f; }

    // Bytes held by the node and edge storage (capacity, not size), for the README's measures.
    std::size_t memory_bytes() const;

private:
    void note_cost(const NavNode& a, const NavNode& b, float cost);

    std::vector<NavNode> nodes_;
    std::vector<std::vector<NavEdge>> edges_;
    std::size_t live_nodes_ = 0;
    std::size_t edge_count_ = 0;
    float min_cost_per_metre_ = 1.0e31f;
};

template <typename Keep>
void NavGraph::keep_edges_if(NodeId id, Keep&& keep) {
    std::vector<NavEdge>& out = edges_[id.value];
    for (std::size_t i = 0; i < out.size();) {
        if (keep(id, out[i])) {
            ++i;
            continue;
        }
        remove_edge(id, out[i].to);
    }
}

}  // namespace engine::nav
