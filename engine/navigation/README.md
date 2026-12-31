# navigation

A navigation graph for 3D worlds, built for turn-based strategy: nodes where a unit can
stand, and directed connections between them that keep their cost apart from their length.
The graph is generated from the scene's collision geometry (colliders, terrain), so it
follows bridges, ramps, caves and stacked floors. Scenes can add waypoints and declared
links: ladders, jumps, doors, teleporters. Scripts ask for a route (`nav.find_path`) or a
turn's movement area (`nav.reachable`).

Everything except `SceneNavigation` is plain C++ with no ECS or physics in it, and is tested
on its own.

| File | What |
|---|---|
| `NavTypes.h` | Value types: `NodeId`, `NavNode`, `NavEdge`, `EdgeDesc`, `NavProfile`, `PathResult`, `ReachableResult`; node and edge flags and kinds. |
| `NavGraph.h/.cpp` | The graph: nodes, directed edges sorted by target, removal without reusing ids, `min_cost_per_metre` for the A* heuristic, `memory_bytes`. |
| `NavSpatialIndex.h/.cpp` | Hashed 3D grid of nodes: neighbours within a radius, the nearest node (searched ring by ring). |
| `NavSearch.h/.cpp` | `find_path` (A*), `reachable` (Dijkstra with a budget), `reachable_path` (a route inside an area); `SearchScratch` keeps their buffers. |
| `NavSurface.h` | `SurfaceSource`: what generation asks of the world (surfaces under a column, whether a capsule passes, water height, walkable or not). |
| `NavGenerate.h/.cpp` | `NodeGenerator`: nodes on every upward surface of each sample column of a region. |
| `NavConnect.h/.cpp` | `ConnectionGenerator`: connections between nearby nodes that pass the validation rules; rejected pairs with their reason. |
| `NavDesc.h` | `NavigationDesc` (the `navigation` component), `LinkDesc`, named profiles. |
| `NavFile.h/.cpp` | The generated graph as a cache file, with a signature. |
| `SceneNavigation.h/.cpp` | The scene bridge: components, physics as a `SurfaceSource`, the build, the cache, queries, the navigation view. Owned by `GameSession`. |

## Design

- **Directed edges.** Every stored edge goes one way. A two-way connection is two edges, and
  each can have its own cost: uphill is dearer than downhill, and a ladder is slower to climb
  than to slide down. A ledge gives a single edge, down.
- **Profiles, not unit types.** An edge stores what the movement takes: its slope, its
  highest step and its kind (walk, climb, swim, fly, special). A `NavProfile` says what a unit
  can do: maximum slope and step, which kinds it may use, and a cost scale. Searches skip the
  edges a profile does not allow, so one graph serves every profile. The default profile for
  scripts allows every edge. Named profiles come from the `navigation` component and start
  from its generation limits.
- **Searches.**
  - A* uses the 3D distance × `min_cost_per_metre` × `cost_scale` as its heuristic. That
    stays admissible and consistent even when some edges cost less than their length (a
    downhill road, a teleporter).
  - `reachable` is Dijkstra cut off at the budget. It returns the nodes in the order they
    were settled, cheapest first, each with the node it was reached from. A route to any of
    them then needs no second search (`nav.path_to`).
  - Ties break by node id, so results are the same on every run and machine.
  - `SearchScratch` marks visited nodes with generation stamps and reserves its heap up
    front. Once warm, a search allocates nothing except the result it returns.
- **Node ids stay valid.** A removed node keeps its id and is flagged as removed. Ids are not
  handed out again until the graph is cleared, so a script that holds a node number never
  finds it pointing somewhere else.
- **Threading.** Main thread only. Generation queries the physics world, which is
  single-threaded. Searches are cheap (see below).

## Generation

The `navigation` component gives a region (`bounds`). The region is sampled in columns every
`spacing` metres, each moved by a deterministic jitter (`jitter` × spacing, hashed from the
column and the `seed`) so the graph does not look like a grid. For each column:

1. **Surfaces.** A ray straight down through the region (`PhysicsWorld::raycast_all`) finds
   every surface in the column. Each upward-facing surface becomes a candidate, so one
   (x, z) can give several nodes: on a bridge and under it, on each floor of a building.
   The ray skips back faces and downward normals, and merges hits within 1 mm (where two
   triangles share an edge).
2. **Filters.** A candidate is dropped if:
   - it is steeper than `max_slope`;
   - it lies on a collider tagged with one of `no_walk_tags`;
   - it is closer than `min_distance` to an existing node;
   - the agent's capsule (`agent.radius`, `agent.height`) does not fit there: low ceilings,
     inside rocks, against walls.
   Under water deeper than `wade_depth`, the node is flagged as water.

Then each node is connected to its neighbours within `connect_radius` (default 1.75 ×
spacing). A pair is connected only if it passes every rule below; otherwise it is kept as a
rejected pair with its reason, for the navigation view.

| Rule | Rejects the pair when |
|---|---|
| Distance | the nodes are farther apart than `connect_radius`. |
| Ground | following the ground from the higher node down to the lower finds a gap (no surface within a step or a drop of the last one), so the deck of a bridge never connects to the ground under it. |
| Surface | the ground on the way is not walkable (`no_walk_tags`). |
| Limits | a step up is higher than `max_step`, or a drop is deeper than `max_drop`. A drop within `max_drop` but deeper than `max_step` gives a one-way edge, down. |
| Obstacle | the agent's capsule, swept along the simplified ground profile, hits something: a wall, a pillar, a gap too narrow. |

- **Sweep height.** The capsule is swept a little above the ground: `agent_lift = min(max(max_step,
  r·(1/cos(slope) − 1)) + 0.02, 0.5·height)`. Steps and slopes the agent can take then do not
  count as obstacles.
- **Drops.** A drop sweeps one agent radius past the ledge before going down, so a unit does
  not clip the edge as it steps off.
- **Costs.** An edge costs its ground length × (1 + `uphill_cost` · climbed / run +
  `downhill_cost` · descended / run). When either end is under water the length counts
  (1 + `water_cost`) times, and the edge's kind becomes swim.

Declared links (`nav_link`, `nav.link`) skip validation. They are flagged as explicit and are
never replaced by generation or rebuilds.

## Scene components

```json
{ "id": "nav", "navigation": {
    "bounds": { "center": [0, 3, 0], "size": [48, 14, 48] },
    "spacing": 1.5, "jitter": 0.2, "min_distance": 1,
    "agent": { "radius": 0.4, "height": 1.8 },
    "max_slope": 50, "max_step": 0.4, "max_drop": 1, "connect_radius": 0, "wade_depth": 0.5,
    "uphill_cost": 1, "downhill_cost": 0, "water_cost": 1,
    "layers": ["static"], "no_walk_tags": ["roof"],
    "max_nodes": 262144, "seed": 1, "build_steps": 0, "cache": true,
    "profiles": { "infantry": { "max_step": 0.3 }, "scout": { "climb": true, "swim": true, "cost_scale": 0.8 } } } },
{ "id": "ladder_bottom", "transform": { "position": [-12, 0, -4.3] }, "nav_waypoint": {},
  "nav_link": [ { "to": "ladder_top", "kind": "climb", "cost": 7, "cost_back": 4 } ] },
{ "id": "ladder_top", "transform": { "position": [-12, 5, -6] }, "nav_waypoint": { "kind": "special" } }
```

- **`navigation`** (one per scene; a second one is ignored with a warning). `bounds` is
  required unless `"generate": false`, which makes a graph of waypoints only.
  - `layers`: the physics layers the graph is made from. The default is the static layer, so
    dynamic bodies and characters are left out.
  - `build_steps` > 0 spreads the build over frames, that many work units per frame (a work
    unit is one column, or one node's connections). Runs with `--fixed-dt` stay identical.
  - Profile keys: `max_slope` (degrees), `max_step`, `cost_scale`, `climb`, `swim`, `fly`,
    `special`.
- **`nav_waypoint`**: a node at the entity's world position.
  - `kind`: `"manual"` (default) or `"special"` (a place worth marking: a bridge end, a
    cave mouth).
  - `connect`: `"auto"` (default) connects the waypoint to the nodes around it by the same
    rules as generated nodes; `"none"` leaves it to links.
- **`nav_link`**: one link or a list. Each link has:
  - `to`: the id of the entity with the other waypoint;
  - `kind`: `"walk"`, `"climb"`, `"swim"`, `"fly"` or `"special"`;
  - `bidirectional` (default true);
  - `cost` and `cost_back` (default: the distance, and then the same as `cost`).

Lua's `nav.*` is described in `engine/scripting/README.md` ("Navigation").

## Cache

A generated graph is written to `baked/<scene stem>/navigation.bin` (gitignored in
examples). The next start reads it when its signature still matches. Writes go to a temporary
file that is then renamed, so a crash never leaves half a file. The signature hashes:

- for every entity with a collider, a terrain, vegetation, foliage, a destructible or a
  navigation component: its JSON as the scene file would save it, plus its world position (a
  parent's transform moves it too);
- what the file does not say (`GameSession::navigation_world_signature`): terrain heights and
  holes, and the size and time of the model files that colliders take their shape from.

Waypoints and links always come from the scene, not from the cache. A stale or unreadable
cache is logged and the graph is generated again. Set `"cache": false` to never write one.

## Run-time changes

- `nav.add_waypoint`, `nav.link`, `nav.unlink`: procedural content. A spawned entity with
  `nav_waypoint` gets its node, and a destroyed one takes its node with it.
- `nav.set_blocked(node, true)`: a node that is never entered, for example where a unit
  stands. The start of a search may be blocked. Occupancy is up to the game: nothing blocks
  nodes by itself.
- `nav.rebuild(center, radius)`: the world changed in a horizontal disc (a wall fell, a
  bridge was built). The disc's generated nodes go, new ones are sampled, and the
  connections of every node within reach are made again. Waypoints and declared links stay.
  `nav.rebuild()` regenerates the whole region the same way.

## Navigation view (N)

N (or `ENGINE_NAV_VIEW=1`, or "Navigation graph (N)" in the editor's Debug views) draws the
graph within 60 m of the camera into the physics view's line list, after the physics view's
own lines when both are on. The physics view then leaves 40 000 of the list's 200 000 lines
free for it (`DebugViewParams::reserve_lines`), so a dense level mesh cannot crowd it out. A label with the counts, line total and build time sits at the
bottom right, with the color legend (`kNavDebugLegend`) under it. The view draws:

- generated nodes (crosses; water nodes darker blue) and waypoints (diamonds: yellow manual,
  orange special);
- blocked nodes (red);
- two-way connections once, in green; one-way connections in orange with an arrow head;
  swim edges in blue; declared links in yellow;
- the last route (white, drawn first so it survives the line cap);
- the last reachable area as bars colored by cost, green (cheap) to red (the budget);
- rejected pairs, colored by rule. These are off by default: `nav.set_debug({ rejected = true })`.

`nav.set_debug` turns each layer on and off.

## Measured costs

`engine_tests "[.bench][navigation]"` (Apple M4 Pro, Release): a 320 m hilly terrain
(height 12) with a 256 × 256 m region sampled every 1.5 m, with real physics.

| What | Cost |
|---|---|
| Graph | 28 809 nodes, 229 088 edges |
| Build (nodes and connections, one thread) | 429 ms |
| Load from the cache | 26 ms |
| Memory | 6.6 MB (7.4 MB with the vectors' spare capacity) |
| A*, corner to corner (164 nodes on the route) | 0.98 ms |
| `reachable`, budget 15 (196 nodes) | 0.007 ms |
| Nearest node | 2.3 µs per query |

The example (`examples/navigation`, 48 × 48 m, 1015 nodes) builds in about 12 ms and loads
from its cache in about 1.5 ms. Searches allocate nothing once their buffers have grown,
except the results returned to Lua.

### Storage: compressed sparse rows evaluated, not adopted

Each node keeps its own vector of outgoing edges. Compressed sparse rows (CSR: one edge array
plus an offset per node) would save the 24-byte vector header per node, less 4 bytes for the
offset. On the bench map that is 6.56 MB → 6.01 MB, 8 % less; the edges themselves dominate
the memory. It would also make waypoints, links, `set_blocked` neighbours and regional rebuilds
cost a rebuild of the arrays. Not worth it at these sizes. If graphs grow to millions of
nodes, a frozen CSR copy for searches would be the step to take.

## Not done yet

- Trees in the vegetation's collider pool (`trunks.pool`, near the player only) are not part
  of the graph. Cooked trunk tiles are, as static bodies.
- No automatic occupancy: units do not block nodes unless scripts call `nav.set_blocked`.
- Run-time terrain erosion and destruction do not update the graph by themselves; call
  `nav.rebuild(center, radius)` where the world changed.
- No route smoothing (string pulling): routes go node to node.
- No hierarchical search for very large maps, and no free-flight graph (fly edges come only
  from declared links).
- The build runs on the main thread, spread over frames with `build_steps`; it does not use
  workers.
