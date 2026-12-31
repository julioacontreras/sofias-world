#include "navigation/NavGraph.h"

#include <algorithm>

namespace engine::nav {
namespace {

auto lower(std::vector<NavEdge>& edges, NodeId to) {
    return std::lower_bound(edges.begin(), edges.end(), to, [](const NavEdge& e, NodeId t) { return e.to < t; });
}
auto lower(const std::vector<NavEdge>& edges, NodeId to) {
    return std::lower_bound(edges.begin(), edges.end(), to, [](const NavEdge& e, NodeId t) { return e.to < t; });
}

}  // namespace

void NavGraph::clear() {
    nodes_.clear();
    edges_.clear();
    live_nodes_ = 0;
    edge_count_ = 0;
    min_cost_per_metre_ = 1.0e31f;
}

void NavGraph::reserve(std::size_t nodes) {
    nodes_.reserve(nodes);
    edges_.reserve(nodes);
}

NodeId NavGraph::add_node(const NavNode& node) {
    if (nodes_.size() >= NodeId::kInvalid) return {};
    NavNode n = node;
    n.flags = static_cast<std::uint8_t>(n.flags & ~kNodeRemoved);
    nodes_.push_back(n);
    edges_.emplace_back();
    ++live_nodes_;
    return NodeId{static_cast<std::uint32_t>(nodes_.size() - 1)};
}

void NavGraph::remove_node(NodeId id) { remove_nodes(std::span(&id, 1)); }

void NavGraph::remove_nodes(std::span<const NodeId> ids) {
    std::size_t marked = 0;
    for (NodeId id : ids) {
        if (!valid(id)) continue;
        NavNode& n = nodes_[id.value];
        n.flags = static_cast<std::uint8_t>(n.flags | kNodeRemoved);
        edge_count_ -= edges_[id.value].size();
        edges_[id.value].clear();
        edges_[id.value].shrink_to_fit();
        --live_nodes_;
        ++marked;
    }
    if (marked == 0) return;
    // Edges into removed nodes, and the paired flag of edges whose reverse went.
    for (std::size_t from = 0; from < edges_.size(); ++from) {
        std::vector<NavEdge>& out = edges_[from];
        const std::size_t before = out.size();
        std::erase_if(out, [&](const NavEdge& e) { return (nodes_[e.to.value].flags & kNodeRemoved) != 0; });
        edge_count_ -= before - out.size();
    }
}

void NavGraph::note_cost(const NavNode& a, const NavNode& b, float cost) {
    const float d = glm::distance(a.position, b.position);
    if (d > 1e-4f) min_cost_per_metre_ = std::min(min_cost_per_metre_, cost / d);
}

bool NavGraph::add_edge(NodeId from, const NavEdge& edge) {
    if (!valid(from) || !valid(edge.to) || from == edge.to || !(edge.cost >= 0.0f) || !std::isfinite(edge.cost)) {
        return false;
    }
    std::vector<NavEdge>& out = edges_[from.value];
    auto it = lower(out, edge.to);
    NavEdge e = edge;
    std::vector<NavEdge>& back = edges_[edge.to.value];
    const auto rev = lower(back, from);
    const bool paired = rev != back.end() && rev->to == from;
    e.flags = static_cast<std::uint8_t>(paired ? (e.flags | kEdgePaired) : (e.flags & ~kEdgePaired));
    if (paired) rev->flags = static_cast<std::uint8_t>(rev->flags | kEdgePaired);
    if (it != out.end() && it->to == edge.to) {
        *it = e;
    } else {
        out.insert(it, e);
        ++edge_count_;
    }
    note_cost(nodes_[from.value], nodes_[edge.to.value], e.cost);
    return true;
}

bool NavGraph::connect(NodeId a, NodeId b, const EdgeDesc& desc, bool bidirectional, float distance) {
    if (!valid(a) || !valid(b) || a == b) return false;
    const float d = distance >= 0.0f ? distance : glm::distance(nodes_[a.value].position, nodes_[b.value].position);
    NavEdge e;
    e.to = b;
    e.distance = d;
    e.cost = desc.cost >= 0.0f ? desc.cost : d;
    e.slope = desc.slope;
    e.step = desc.step;
    e.kind = desc.kind;
    e.flags = desc.flags;
    if (!add_edge(a, e)) return false;
    if (!bidirectional) return true;
    e.to = a;
    e.cost = desc.cost_back >= 0.0f ? desc.cost_back : (desc.cost >= 0.0f ? desc.cost : d);
    return add_edge(b, e);
}

bool NavGraph::remove_edge(NodeId from, NodeId to) {
    if (from.value >= edges_.size() || to.value >= edges_.size()) return false;
    std::vector<NavEdge>& out = edges_[from.value];
    const auto it = lower(out, to);
    if (it == out.end() || it->to != to) return false;
    out.erase(it);
    --edge_count_;
    std::vector<NavEdge>& back = edges_[to.value];
    if (const auto rev = lower(back, from); rev != back.end() && rev->to == from) {
        rev->flags = static_cast<std::uint8_t>(rev->flags & ~kEdgePaired);
    }
    return true;
}

const NavEdge* NavGraph::find_edge(NodeId from, NodeId to) const {
    if (from.value >= edges_.size()) return nullptr;
    const std::vector<NavEdge>& out = edges_[from.value];
    const auto it = lower(out, to);
    return it != out.end() && it->to == to ? &*it : nullptr;
}

void NavGraph::set_flag(NodeId id, std::uint8_t flag, bool on) {
    if (!valid(id)) return;
    NavNode& n = nodes_[id.value];
    n.flags = static_cast<std::uint8_t>(on ? (n.flags | flag) : (n.flags & ~flag));
}

std::size_t NavGraph::memory_bytes() const {
    std::size_t bytes = nodes_.capacity() * sizeof(NavNode) + edges_.capacity() * sizeof(std::vector<NavEdge>);
    for (const std::vector<NavEdge>& e : edges_) bytes += e.capacity() * sizeof(NavEdge);
    return bytes;
}

}  // namespace engine::nav
