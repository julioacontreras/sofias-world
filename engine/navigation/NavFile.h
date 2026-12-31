#pragma once

// The generated graph on disk (engine/navigation/README.md "Cache"): baked/<scene>/navigation.bin
// in the game folder, next to the lightmap bakes. A file is used only when its signature matches
// the one the scene computes from everything that decides the graph (the navigation parameters,
// the waypoints and links, the static colliders and terrains); otherwise the graph is generated
// and the file written again.
//
// Format (little-endian, version kNavFileVersion):
//   u32 magic 'ENAV', u32 version, u64 signature, u32 flags (1 = truncated), u64 rejected pairs,
//   u32 nodes, u32 waypoints: { u16 length, chars (the entity id), u32 node }...,
//   nodes: { f32 x, y, z, slope, u8 kind, u8 flags, u16 0, u32 user }...,
//   per node: u32 edges, { u32 to, f32 distance, cost, slope, step, u8 kind, u8 flags, u16 0 }...
// Removed nodes are kept (flagged) so the ids stay the same.

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "navigation/NavGraph.h"

namespace engine::nav {

inline constexpr std::uint32_t kNavFileVersion = 1;

struct NavFileInfo {
    std::uint64_t signature = 0;
    bool truncated = false;
    std::uint64_t rejected = 0;
    std::vector<std::pair<std::string, NodeId>> waypoints;  // entity id -> node
};

bool write_graph(const std::filesystem::path& file, const NavGraph& graph, const NavFileInfo& info, std::string& error);
// Reads a graph whose signature is `signature`. False (and `error`) for a missing or damaged file,
// another version, or another signature (`error` says which).
bool read_graph(const std::filesystem::path& file, std::uint64_t signature, NavGraph& graph, NavFileInfo& info,
                std::string& error);

}  // namespace engine::nav
