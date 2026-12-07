/// @file model.ixx
/// @brief Partition `LineSimulator:model`: the typed, frontend-neutral line
///        description, its enums and every named limit.
/// @see Specs §3.5, §3.6, §3.8
export module LineSimulator:model;

import std;

export namespace LS {

// ---------------------------------------------------------------------------
// Limits (Specs §3.6). Defined once and used by the parser, compile and tests.
// ---------------------------------------------------------------------------

inline constexpr std::uint8_t kSchemaVersion{2};      ///< JSON schema version
inline constexpr std::size_t maxBodyBytes{2097152};   ///< bytes, request body
inline constexpr std::size_t maxIssues{64};           ///< issues and warnings
inline constexpr std::size_t maxIdLength{64};         ///< characters per id
inline constexpr std::size_t maxItems{255};           ///< item types
inline constexpr std::size_t maxTagsPerItem{56};      ///< tags per item
inline constexpr std::size_t maxOperations{1024};     ///< all operation kinds
inline constexpr std::size_t minComponents{3};        ///< all nodes and belts
inline constexpr std::size_t maxComponents{2048};     ///< all nodes and belts
inline constexpr std::size_t maxStations{512};        ///< stations
inline constexpr std::size_t minSplitterOutputs{2};   ///< per splitter
inline constexpr std::size_t maxSplitterOutputs{16};  ///< per splitter
inline constexpr std::size_t minMergerInputs{2};      ///< per merger
inline constexpr std::size_t maxMergerInputs{16};     ///< per merger
inline constexpr std::size_t maxStationInputs{16};    ///< per station
inline constexpr std::size_t maxSinkInputs{16};       ///< per sink
inline constexpr std::size_t maxOpsPerStation{32};    ///< `ops` entries
inline constexpr std::size_t maxConsumesPerOp{7};     ///< consumed units
inline constexpr std::size_t maxSlotsPerStation{8};   ///< base + consumed
inline constexpr std::uint32_t maxBeltCapacity{64};   ///< units per belt
inline constexpr std::uint32_t maxDuration{8640000};  ///< ticks (1 day)
inline constexpr std::uint32_t maxHorizon{3153600000u}; ///< ticks (365 days)
inline constexpr std::uint32_t maxWarmup{1576800000u}; ///< ticks
inline constexpr std::uint32_t maxReplications{1000}; ///< replications
inline constexpr std::uint64_t maxSeed{9007199254740991ull}; ///< 2^53 - 1
inline constexpr std::size_t maxStates{4096};         ///< item states
inline constexpr std::uint32_t maxBuckets{256};       ///< series buckets
inline constexpr std::size_t stackStateMax{131072};   ///< bytes, §5.1
inline constexpr std::uint64_t defaultJobBytes{1073741824ull}; ///< bytes, §9.6
inline constexpr std::uint32_t tickMs{10};            ///< milliseconds per tick

// ---------------------------------------------------------------------------
// Enums
// ---------------------------------------------------------------------------

/// Duration distribution of one station operation entry.
enum class Dist : std::uint8_t {
  Normal,      ///< truncated normal (JSON `normal`)
  Lognormal,   ///< truncated lognormal (JSON `lognormal`)
  Exponential, ///< truncated exponential; `Model` only, not reachable from JSON
};

/// How a splitter chooses an output.
enum class OutputPolicy : std::uint8_t {
  ShortestQueue, ///< lowest output occupancy
  RoundRobin,    ///< cyclic pointer
  Random,        ///< uniform among candidates, from the splitter's stream
  FillFirst,     ///< lowest output index with room
};

/// How a station or merger chooses among available units.
enum class InputPolicy : std::uint8_t {
  FirstBlocked, ///< longest waiting (`laneTime`) first
  OldestFirst,  ///< oldest age first
  RoundRobin,   ///< cyclic over input positions
  Priority,     ///< lowest input position first
};

// ---------------------------------------------------------------------------
// Model structs (Specs §3.8). Array order is preserved; strings are ids.
// ---------------------------------------------------------------------------

/// An item type with an optional tag mask (`needs`, `consumes`).
struct Requirement {
  std::string itemId;            ///< item id
  std::vector<std::string> tags; ///< required tags, 0..56, unique
};

/// Declaration of an item type.
struct ItemDecl {
  std::string id;                ///< item id
  std::vector<std::string> tags; ///< declared tags; order defines tag bits
};

/// Operation that changes the item type (tags cleared).
struct TransformOp {
  std::string id;                    ///< operation id
  Requirement needs;                 ///< base item requirement
  std::string output;                ///< resulting item id
  std::vector<Requirement> consumes; ///< consumed units, 0..7
};

/// Operation that adds tags to the base item.
struct TagOp {
  std::string id;                ///< operation id
  Requirement needs;             ///< base item requirement
  std::vector<std::string> adds; ///< tags added, 1..56, unique
};

/// Operation that consumes units and adds tags to the base item.
struct AttachOp {
  std::string id;                    ///< operation id
  Requirement needs;                 ///< base item requirement
  std::vector<Requirement> consumes; ///< consumed units, 1..7
  std::vector<std::string> adds;     ///< tags added, 1..56, unique
};

/// One entry of a station's recipe.
struct StationOp {
  std::string opId;          ///< operation id
  std::uint32_t mean{1};     ///< ticks, 1..8640000
  std::uint32_t sd{0};       ///< ticks, 0..8640000; 0 means constant
  Dist dist{Dist::Normal};   ///< distribution
};

/// Unlimited source of one item type.
struct Source {
  std::string id;     ///< component id
  std::string itemId; ///< emitted item
  std::string output; ///< output belt id
};

/// Fan-out node.
struct Splitter {
  std::string id;                   ///< component id
  std::string input;                ///< input belt id
  std::vector<std::string> outputs; ///< output belt ids, 2..16, unique
  OutputPolicy policy{OutputPolicy::ShortestQueue}; ///< routing policy
};

/// Fan-in node (conveyor junction), zero time.
struct Merger {
  std::string id;                  ///< component id
  std::vector<std::string> inputs; ///< input belt ids, 2..16, unique
  std::string output;              ///< output belt id
  InputPolicy policy{InputPolicy::FirstBlocked}; ///< selection policy
};

/// Work station running one fixed recipe.
struct Station {
  std::string id;                  ///< component id
  std::vector<std::string> inputs; ///< input belt ids, 1..16, unique
  std::string output;              ///< output belt id
  InputPolicy policy{InputPolicy::FirstBlocked}; ///< selection policy
  std::vector<StationOp> ops;      ///< recipe in execution order, 1..32
};

/// End of the line; never blocks.
struct Sink {
  std::string id;                  ///< component id
  std::vector<std::string> inputs; ///< input belt ids, 1..16, unique
  Requirement needs;               ///< final requirement
};

/// Accumulating conveyor with a pick area.
struct Belt {
  std::string id;             ///< component id
  std::string from;           ///< producer node id
  std::string to;             ///< consumer node id
  std::uint32_t travelTime{1}; ///< ticks, 1..8640000
  std::uint8_t capacity{1};   ///< units, 1..64
};

/// Run settings (all required in JSON).
struct RunSettings {
  std::uint64_t seed{0};          ///< 0..2^53-1
  std::uint16_t replications{1};  ///< 1..1000
  std::uint32_t horizon{1};       ///< ticks, 1..3153600000
  std::uint32_t warmup{0};        ///< ticks, 0..floor(horizon/2)
  std::uint8_t confidence{95};    ///< 90, 95 or 99
};

/// A complete line description.
struct Model {
  std::uint8_t version{kSchemaVersion}; ///< schema version, must be 2
  std::vector<ItemDecl> items;          ///< 1..255
  std::vector<TransformOp> transforms;  ///< operations.transform
  std::vector<TagOp> tags;              ///< operations.tag
  std::vector<AttachOp> attaches;       ///< operations.attach
  std::vector<Source> sources;          ///< at least 1
  std::vector<Splitter> splitters;      ///< any
  std::vector<Merger> mergers;          ///< any
  std::vector<Station> stations;        ///< at most 512
  std::vector<Sink> sinks;              ///< at least 1
  std::vector<Belt> belts;              ///< at least 1
  RunSettings run;                      ///< run settings
};

} // namespace LS
