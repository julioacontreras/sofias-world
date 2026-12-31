#include "navigation/NavFile.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

namespace engine::nav {
namespace {

constexpr std::uint32_t kMagic = 0x56414E45u;  // "ENAV"

class Writer {
public:
    template <typename T>
    void put(const T& v) {
        const auto* p = reinterpret_cast<const char*>(&v);
        bytes.insert(bytes.end(), p, p + sizeof(T));
    }
    std::vector<char> bytes;
};

class Reader {
public:
    explicit Reader(const std::vector<char>& b) : bytes_(b) {}
    template <typename T>
    bool get(T& v) {
        if (pos_ + sizeof(T) > bytes_.size()) return false;
        std::memcpy(&v, bytes_.data() + pos_, sizeof(T));
        pos_ += sizeof(T);
        return true;
    }
    bool get_string(std::string& s, std::size_t n) {
        if (pos_ + n > bytes_.size()) return false;
        s.assign(bytes_.data() + pos_, n);
        pos_ += n;
        return true;
    }
    bool at_end() const { return pos_ == bytes_.size(); }

private:
    const std::vector<char>& bytes_;
    std::size_t pos_ = 0;
};

}  // namespace

bool write_graph(const std::filesystem::path& file, const NavGraph& graph, const NavFileInfo& info, std::string& error) {
    Writer w;
    w.put(kMagic);
    w.put(kNavFileVersion);
    w.put(info.signature);
    w.put(static_cast<std::uint32_t>(info.truncated ? 1u : 0u));
    w.put(info.rejected);
    w.put(graph.capacity());
    w.put(static_cast<std::uint32_t>(info.waypoints.size()));
    for (const auto& [id, node] : info.waypoints) {
        w.put(static_cast<std::uint16_t>(std::min<std::size_t>(id.size(), 0xFFFF)));
        w.bytes.insert(w.bytes.end(), id.begin(), id.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(id.size(), 0xFFFF)));
        w.put(node.value);
    }
    for (const NavNode& n : graph.nodes()) {
        w.put(n.position.x);
        w.put(n.position.y);
        w.put(n.position.z);
        w.put(n.slope);
        w.put(static_cast<std::uint8_t>(n.kind));
        w.put(n.flags);
        w.put(std::uint16_t{0});
        w.put(n.user);
    }
    for (std::uint32_t i = 0; i < graph.capacity(); ++i) {
        const auto edges = graph.edges(NodeId{i});
        w.put(static_cast<std::uint32_t>(edges.size()));
        for (const NavEdge& e : edges) {
            w.put(e.to.value);
            w.put(e.distance);
            w.put(e.cost);
            w.put(e.slope);
            w.put(e.step);
            w.put(static_cast<std::uint8_t>(e.kind));
            w.put(e.flags);
            w.put(std::uint16_t{0});
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    // Written next to the target and renamed: a reader never sees half a file.
    const std::filesystem::path tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = std::format("cannot write {}", tmp.string());
            return false;
        }
        out.write(w.bytes.data(), static_cast<std::streamsize>(w.bytes.size()));
        if (!out) {
            error = std::format("cannot write {}", tmp.string());
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        error = std::format("cannot rename {} to {}: {}", tmp.string(), file.string(), ec.message());
        return false;
    }
    return true;
}

bool read_graph(const std::filesystem::path& file, std::uint64_t signature, NavGraph& graph, NavFileInfo& info,
                std::string& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "no cached graph";
        return false;
    }
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Reader r(bytes);
    std::uint32_t magic = 0, version = 0, flags = 0, nodes = 0, waypoints = 0;
    std::uint64_t sig = 0;
    if (!r.get(magic) || magic != kMagic || !r.get(version)) {
        error = "not a navigation graph file";
        return false;
    }
    if (version != kNavFileVersion) {
        error = std::format("format version {} (this engine reads {})", version, kNavFileVersion);
        return false;
    }
    if (!r.get(sig) || !r.get(flags) || !r.get(info.rejected) || !r.get(nodes) || !r.get(waypoints)) {
        error = "truncated file";
        return false;
    }
    if (sig != signature) {
        error = "the scene changed since it was written";
        return false;
    }
    info.signature = sig;
    info.truncated = (flags & 1u) != 0;
    info.waypoints.clear();
    for (std::uint32_t i = 0; i < waypoints; ++i) {
        std::uint16_t len = 0;
        std::string id;
        std::uint32_t node = 0;
        if (!r.get(len) || !r.get_string(id, len) || !r.get(node) || node >= nodes) {
            error = "damaged waypoint table";
            return false;
        }
        info.waypoints.emplace_back(std::move(id), NodeId{node});
    }
    graph.clear();
    graph.reserve(nodes);
    std::vector<NodeId> removed;
    for (std::uint32_t i = 0; i < nodes; ++i) {
        NavNode n;
        std::uint8_t kind = 0;
        std::uint16_t pad = 0;
        if (!r.get(n.position.x) || !r.get(n.position.y) || !r.get(n.position.z) || !r.get(n.slope) || !r.get(kind) ||
            !r.get(n.flags) || !r.get(pad) || !r.get(n.user) || kind > static_cast<std::uint8_t>(NodeKind::Special)) {
            error = "damaged node table";
            return false;
        }
        n.kind = static_cast<NodeKind>(kind);
        if ((n.flags & kNodeRemoved) != 0) removed.push_back(NodeId{i});
        graph.add_node(n);
    }
    for (std::uint32_t i = 0; i < nodes; ++i) {
        std::uint32_t count = 0;
        if (!r.get(count)) {
            error = "damaged edge table";
            return false;
        }
        for (std::uint32_t k = 0; k < count; ++k) {
            NavEdge e;
            std::uint8_t kind = 0;
            std::uint16_t pad = 0;
            if (!r.get(e.to.value) || !r.get(e.distance) || !r.get(e.cost) || !r.get(e.slope) || !r.get(e.step) ||
                !r.get(kind) || !r.get(e.flags) || !r.get(pad) || e.to.value >= nodes || kind >= kEdgeKindCount) {
                error = "damaged edge table";
                return false;
            }
            e.kind = static_cast<EdgeKind>(kind);
            graph.add_edge(NodeId{i}, e);
        }
    }
    if (!r.at_end()) {
        error = "unexpected data at the end";
        return false;
    }
    graph.remove_nodes(removed);
    return true;
}

}  // namespace engine::nav
