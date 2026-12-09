/// @file compile.cpp
/// @brief Implementation of `LineSimulator:compile`: passes P0 to P8.
module LineSimulator;

import std;

namespace LS {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr std::array<std::string_view, 6> kindNames{
    "source", "splitter", "merger", "station", "sink", "belt"};

std::string compPath(std::size_t kind, std::size_t i) {
  return std::format("/nodes/{}/{}", kindNames[kind], i);
}

bool validId(std::string_view s) {
  if (s.empty() || s.size() > maxIdLength)
    return false;
  auto alpha{[](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }};
  if (!alpha(s.front()))
    return false;
  return std::ranges::all_of(s, [&](char c) {
    return alpha(c) || (c >= '0' && c <= '9') || c == '_';
  });
}

// ---------------------------------------------------------------------------
// P0: limits
// ---------------------------------------------------------------------------

class LimitCheck {
public:
  explicit LimitCheck(Diagnostics& d) : d_{d} {}

  void size(std::size_t n, const std::string& p, std::size_t lo, std::size_t hi) {
    if (n < lo)
      d_.add(IssueCode::TooFew, p, std::format("needs at least {} entries", lo));
    else if (n > hi)
      d_.add(IssueCode::TooMany, p, std::format("allows at most {} entries", hi));
  }
  void id(std::string_view s, const std::string& p) {
    if (!validId(s))
      d_.add(IssueCode::BadId, p, "id must match ^[A-Za-z][A-Za-z0-9_]{0,63}$");
  }
  void ids(const std::vector<std::string>& v, const std::string& p,
           std::size_t lo, std::size_t hi) {
    size(v.size(), p, lo, hi);
    for (std::size_t i{}; i < v.size(); ++i) {
      id(v[i], p + "/" + std::to_string(i));
      if (std::find(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i), v[i]) !=
          v.begin() + static_cast<std::ptrdiff_t>(i))
        d_.add(IssueCode::DuplicateEntry, p + "/" + std::to_string(i),
               "'" + v[i] + "' is listed twice");
    }
  }
  void req(const Requirement& r, const std::string& p) {
    id(r.itemId, p + "/itemId");
    ids(r.tags, p + "/tags", 0, maxTagsPerItem);
  }
  void range(u64 x, const std::string& p, u64 lo, u64 hi) {
    if (x < lo || x > hi)
      d_.add(IssueCode::OutOfRange, p, std::format("must be in {}..{}", lo, hi));
  }
  void enumVal(u8 v, u8 count, const std::string& p) {
    if (v >= count)
      d_.add(IssueCode::BadEnum, p, "value not in the enumeration");
  }

private:
  Diagnostics& d_;
};

void passLimits(const Model& m, Diagnostics& d) {
  LimitCheck c{d};
  if (m.version != kSchemaVersion) {
    d.add(IssueCode::UnsupportedVersion, "/version",
          std::format("version must be {}", kSchemaVersion));
    return;
  }
  c.size(m.items.size(), "/items", 1, maxItems);
  for (std::size_t i{}; i < m.items.size(); ++i) {
    const std::string p{std::format("/items/{}", i)};
    c.id(m.items[i].id, p + "/id");
    c.ids(m.items[i].tags, p + "/tags", 0, maxTagsPerItem);
  }
  if (m.transforms.size() + m.tags.size() + m.attaches.size() > maxOperations)
    d.add(IssueCode::TooMany, "/operations",
          std::format("at most {} operations in total", maxOperations));
  for (std::size_t i{}; i < m.transforms.size(); ++i) {
    const auto& o{m.transforms[i]};
    const std::string p{std::format("/operations/transform/{}", i)};
    c.id(o.id, p + "/id");
    c.req(o.needs, p + "/needs");
    c.id(o.output, p + "/output");
    c.size(o.consumes.size(), p + "/consumes", 0, maxConsumesPerOp);
    for (std::size_t k{}; k < o.consumes.size(); ++k)
      c.req(o.consumes[k], std::format("{}/consumes/{}", p, k));
  }
  for (std::size_t i{}; i < m.tags.size(); ++i) {
    const auto& o{m.tags[i]};
    const std::string p{std::format("/operations/tag/{}", i)};
    c.id(o.id, p + "/id");
    c.req(o.needs, p + "/needs");
    c.ids(o.adds, p + "/adds", 1, maxTagsPerItem);
  }
  for (std::size_t i{}; i < m.attaches.size(); ++i) {
    const auto& o{m.attaches[i]};
    const std::string p{std::format("/operations/attach/{}", i)};
    c.id(o.id, p + "/id");
    c.req(o.needs, p + "/needs");
    c.size(o.consumes.size(), p + "/consumes", 1, maxConsumesPerOp);
    for (std::size_t k{}; k < o.consumes.size(); ++k)
      c.req(o.consumes[k], std::format("{}/consumes/{}", p, k));
    c.ids(o.adds, p + "/adds", 1, maxTagsPerItem);
  }

  c.size(m.sources.size(), "/nodes/source", 1, maxComponents);
  for (std::size_t i{}; i < m.sources.size(); ++i) {
    const std::string p{compPath(0, i)};
    c.id(m.sources[i].id, p + "/id");
    c.id(m.sources[i].itemId, p + "/itemId");
    c.id(m.sources[i].output, p + "/output");
  }
  for (std::size_t i{}; i < m.splitters.size(); ++i) {
    const auto& s{m.splitters[i]};
    const std::string p{compPath(1, i)};
    c.id(s.id, p + "/id");
    c.id(s.input, p + "/input");
    c.ids(s.outputs, p + "/outputs", minSplitterOutputs, maxSplitterOutputs);
    c.enumVal(static_cast<u8>(s.policy), 4, p + "/outputPolicy");
  }
  for (std::size_t i{}; i < m.mergers.size(); ++i) {
    const auto& s{m.mergers[i]};
    const std::string p{compPath(2, i)};
    c.id(s.id, p + "/id");
    c.id(s.output, p + "/output");
    c.ids(s.inputs, p + "/inputs", minMergerInputs, maxMergerInputs);
    c.enumVal(static_cast<u8>(s.policy), 4, p + "/inputPolicy");
  }
  if (m.stations.size() > maxStations)
    d.add(IssueCode::TooMany, "/nodes/station",
          std::format("at most {} stations", maxStations));
  for (std::size_t i{}; i < m.stations.size(); ++i) {
    const auto& s{m.stations[i]};
    const std::string p{compPath(3, i)};
    c.id(s.id, p + "/id");
    c.id(s.output, p + "/output");
    c.ids(s.inputs, p + "/inputs", 1, maxStationInputs);
    c.enumVal(static_cast<u8>(s.policy), 4, p + "/inputPolicy");
    c.size(s.ops.size(), p + "/ops", 1, maxOpsPerStation);
    for (std::size_t j{}; j < s.ops.size(); ++j) {
      const std::string op{std::format("{}/ops/{}", p, j)};
      c.id(s.ops[j].opId, op + "/opId");
      c.range(s.ops[j].mean, op + "/mean", 1, maxDuration);
      c.range(s.ops[j].sd, op + "/sd", 0, maxDuration);
      c.enumVal(static_cast<u8>(s.ops[j].dist), 3, op + "/dist");
    }
  }
  c.size(m.sinks.size(), "/nodes/sink", 1, maxComponents);
  for (std::size_t i{}; i < m.sinks.size(); ++i) {
    const std::string p{compPath(4, i)};
    c.id(m.sinks[i].id, p + "/id");
    c.ids(m.sinks[i].inputs, p + "/inputs", 1, maxSinkInputs);
    c.req(m.sinks[i].needs, p + "/needs");
  }
  c.size(m.belts.size(), "/nodes/belt", 1, maxComponents);
  for (std::size_t i{}; i < m.belts.size(); ++i) {
    const auto& b{m.belts[i]};
    const std::string p{compPath(5, i)};
    c.id(b.id, p + "/id");
    c.id(b.from, p + "/from");
    c.id(b.to, p + "/to");
    c.range(b.travelTime, p + "/travelTime", 1, maxDuration);
    c.range(b.capacity, p + "/capacity", 1, maxBeltCapacity);
  }
  const std::size_t total{m.sources.size() + m.splitters.size() + m.mergers.size() +
                          m.stations.size() + m.sinks.size() + m.belts.size()};
  if (total < minComponents)
    d.add(IssueCode::TooFew, "/nodes",
          std::format("needs at least {} components", minComponents));
  else if (total > maxComponents)
    d.add(IssueCode::TooMany, "/nodes",
          std::format("at most {} components in total", maxComponents));

  c.range(m.run.seed, "/run/seed", 0, maxSeed);
  c.range(m.run.replications, "/run/replications", 1, maxReplications);
  c.range(m.run.horizon, "/run/horizon", 1, maxHorizon);
  c.range(m.run.warmup, "/run/warmup", 0, maxWarmup);
  if (m.run.confidence != 90 && m.run.confidence != 95 && m.run.confidence != 99)
    d.add(IssueCode::BadEnum, "/run/confidence", "must be one of: 90, 95, 99");
}

// ---------------------------------------------------------------------------
// Shared compile state
// ---------------------------------------------------------------------------

struct CRef {
  u8 kind; ///< 0..4 node kinds, 5 belt
  u16 index;
};

struct OpRef {
  u8 kind; ///< 0 transform, 1 tag, 2 attach
  u16 index;
};

struct Req {
  u8 type{};
  u64 mask{};
  [[nodiscard]] u64 test() const { return (u64{0xFF} << 56) | mask; }
  [[nodiscard]] u64 expected() const { return (u64{type} << 56) | mask; }
  [[nodiscard]] bool matches(u64 w) const { return (w & test()) == expected(); }
  friend bool operator==(const Req&, const Req&) = default;
};

struct OpInfo {
  u8 kind{};
  u8 baseType{};
  u64 needsMask{};
  u64 keep{~u64{0}};
  u64 set{};
  std::vector<Req> consumes;
};

struct Recipe {
  std::vector<Req> slots; ///< slot 0 = base
  u64 keep{~u64{0}};
  u64 set{};
};

struct Ctx {
  const Model& m;
  Diagnostics& d;

  // P1
  std::unordered_map<std::string_view, u16> itemMap;
  std::vector<std::unordered_map<std::string_view, u8>> tagMaps;
  std::unordered_map<std::string_view, OpRef> opMap;
  std::unordered_map<std::string_view, CRef> compMap;

  // P2 (node id = offset[kind] + model index)
  std::array<u16, 6> offset{};
  u16 nNodes{};
  std::vector<u16> producerOf, consumerOf;       ///< belt -> node
  std::vector<std::vector<u16>> inBelts, outBelts; ///< node -> belts

  // P3
  std::vector<u16> topo, level, drainSeq, drainPos, engineIdx;
  std::vector<u16> beltEngine, beltModel;

  // P4, P5
  std::vector<OpInfo> ops; ///< transform, tag, attach in order
  std::vector<u64> sourceWord;
  Req finalReq;
  std::vector<Recipe> recipes;

  // P6
  std::vector<u64> words;          ///< universe U
  std::vector<std::vector<u64>> useful, arrive; ///< per belt, bitset over U
  std::vector<u16> newId;          ///< U -> state id or noIndex
  std::vector<u16> oldOf;          ///< state id -> U
  std::vector<std::vector<u8>> matchOld;  ///< station -> per U: slot bits
  std::vector<std::vector<u16>> mapOld;   ///< station -> per U: mapped U id

  [[nodiscard]] u8 kindOfNode(u16 g) const {
    for (u8 k{4};; --k)
      if (g >= offset[k])
        return k;
  }
  [[nodiscard]] u16 modelOfNode(u16 g) const { return g - offset[kindOfNode(g)]; }
  [[nodiscard]] std::string nodePath(u16 g) const {
    return compPath(kindOfNode(g), modelOfNode(g));
  }
  [[nodiscard]] const std::string& nodeId(u16 g) const {
    switch (kindOfNode(g)) {
    case 0: return m.sources[modelOfNode(g)].id;
    case 1: return m.splitters[modelOfNode(g)].id;
    case 2: return m.mergers[modelOfNode(g)].id;
    case 3: return m.stations[modelOfNode(g)].id;
    default: return m.sinks[modelOfNode(g)].id;
    }
  }
  [[nodiscard]] std::string describe(u64 w) const {
    const u8 t{static_cast<u8>(w >> 56)};
    std::string s{m.items[t - 1].id};
    std::string tags;
    for (u8 b{}; b < 56; ++b)
      if ((w >> b) & 1)
        tags += (tags.empty() ? "" : ",") + m.items[t - 1].tags[b];
    return tags.empty() ? s : s + "{" + tags + "}";
  }
};

// ---------------------------------------------------------------------------
// P1: names
// ---------------------------------------------------------------------------

void passNames(Ctx& c) {
  auto dup{[&](std::string_view id, const std::string& path, const std::string& first) {
    c.d.add(IssueCode::DuplicateId, path + "/id",
            std::format("'{}' is already used at {}", id, first));
  }};
  std::unordered_map<std::string_view, std::string> firstPath;

  for (std::size_t i{}; i < c.m.items.size(); ++i) {
    const auto& it{c.m.items[i]};
    const std::string p{std::format("/items/{}", i)};
    if (auto [pos, ok]{c.itemMap.try_emplace(it.id, static_cast<u16>(i))}; !ok)
      dup(it.id, p, std::format("/items/{}", pos->second));
    std::unordered_map<std::string_view, u8> tm;
    for (std::size_t b{}; b < it.tags.size(); ++b)
      tm.try_emplace(it.tags[b], static_cast<u8>(b));
    c.tagMaps.push_back(std::move(tm));
  }

  auto addOp{[&](std::string_view id, u8 kind, std::size_t i, std::string_view kname) {
    const std::string p{std::format("/operations/{}/{}", kname, i)};
    if (const auto it{firstPath.find(id)}; it != firstPath.end())
      dup(id, p, it->second);
    else {
      firstPath.emplace(id, p);
      c.opMap.emplace(id, OpRef{kind, static_cast<u16>(i)});
    }
  }};
  for (std::size_t i{}; i < c.m.transforms.size(); ++i)
    addOp(c.m.transforms[i].id, 0, i, "transform");
  for (std::size_t i{}; i < c.m.tags.size(); ++i)
    addOp(c.m.tags[i].id, 1, i, "tag");
  for (std::size_t i{}; i < c.m.attaches.size(); ++i)
    addOp(c.m.attaches[i].id, 2, i, "attach");

  firstPath.clear();
  auto addComp{[&](std::string_view id, u8 kind, std::size_t i) {
    const std::string p{compPath(kind, i)};
    if (const auto it{firstPath.find(id)}; it != firstPath.end())
      dup(id, p, it->second);
    else {
      firstPath.emplace(id, p);
      c.compMap.emplace(id, CRef{kind, static_cast<u16>(i)});
    }
  }};
  for (std::size_t i{}; i < c.m.sources.size(); ++i) addComp(c.m.sources[i].id, 0, i);
  for (std::size_t i{}; i < c.m.splitters.size(); ++i) addComp(c.m.splitters[i].id, 1, i);
  for (std::size_t i{}; i < c.m.mergers.size(); ++i) addComp(c.m.mergers[i].id, 2, i);
  for (std::size_t i{}; i < c.m.stations.size(); ++i) addComp(c.m.stations[i].id, 3, i);
  for (std::size_t i{}; i < c.m.sinks.size(); ++i) addComp(c.m.sinks[i].id, 4, i);
  for (std::size_t i{}; i < c.m.belts.size(); ++i) addComp(c.m.belts[i].id, 5, i);
}

// ---------------------------------------------------------------------------
// P2: ports
// ---------------------------------------------------------------------------

void passPorts(Ctx& c) {
  const Model& m{c.m};
  c.offset[0] = 0;
  c.offset[1] = static_cast<u16>(m.sources.size());
  c.offset[2] = static_cast<u16>(c.offset[1] + m.splitters.size());
  c.offset[3] = static_cast<u16>(c.offset[2] + m.mergers.size());
  c.offset[4] = static_cast<u16>(c.offset[3] + m.stations.size());
  c.nNodes = static_cast<u16>(c.offset[4] + m.sinks.size());
  c.offset[5] = c.nNodes;
  const std::size_t nb{m.belts.size()};
  c.producerOf.assign(nb, noIndex);
  c.consumerOf.assign(nb, noIndex);

  // Step 1: belt endpoints.
  std::vector<u16> fromNode(nb, noIndex), toNode(nb, noIndex);
  std::vector<bool> ok(nb, false);
  for (std::size_t i{}; i < nb; ++i) {
    const auto& b{m.belts[i]};
    const std::string p{compPath(5, i)};
    bool good{true};
    auto resolve{[&](const std::string& id, const std::string& fp, bool isFrom) -> u16 {
      const auto it{c.compMap.find(id)};
      if (it == c.compMap.end()) {
        c.d.add(IssueCode::UnknownReference, fp, "'" + id + "' names no component");
        return noIndex;
      }
      const u8 k{it->second.kind};
      const bool allowed{isFrom ? (k <= 3) : (k >= 1 && k <= 4)};
      if (!allowed) {
        c.d.add(IssueCode::WrongKindReference, fp,
                std::format("'{}' is a {}, which cannot be a belt's {}", id,
                            kindNames[k], isFrom ? "producer" : "consumer"));
        return noIndex;
      }
      return static_cast<u16>(c.offset[k] + it->second.index);
    }};
    fromNode[i] = resolve(b.from, p + "/from", true);
    toNode[i] = resolve(b.to, p + "/to", false);
    if (fromNode[i] == noIndex || toNode[i] == noIndex)
      good = false;
    else if (fromNode[i] == toNode[i]) {
      c.d.add(IssueCode::BeltSelfLoop, p, "a belt cannot start and end at the same node");
      good = false;
    }
    ok[i] = good;
  }

  // Step 2: port claims.
  auto claim{[&](const std::string& id, const std::string& pp, u16 node, bool output) {
    const auto it{c.compMap.find(id)};
    if (it == c.compMap.end()) {
      c.d.add(IssueCode::UnknownReference, pp, "'" + id + "' names no component");
      return;
    }
    if (it->second.kind != 5) {
      c.d.add(IssueCode::WrongKindReference, pp,
              std::format("'{}' is a {}, not a belt", id, kindNames[it->second.kind]));
      return;
    }
    auto& slot{output ? c.producerOf[it->second.index] : c.consumerOf[it->second.index]};
    if (slot != noIndex) {
      c.d.add(IssueCode::BeltClaimedTwice, pp,
              std::format("belt '{}' is already the {} of '{}'", id,
                          output ? "output" : "input", c.nodeId(slot)));
      return;
    }
    slot = node;
  }};
  for (std::size_t i{}; i < m.sources.size(); ++i)
    claim(m.sources[i].output, compPath(0, i) + "/output", static_cast<u16>(c.offset[0] + i), true);
  for (std::size_t i{}; i < m.splitters.size(); ++i) {
    const auto& s{m.splitters[i]};
    const u16 g{static_cast<u16>(c.offset[1] + i)};
    claim(s.input, compPath(1, i) + "/input", g, false);
    for (std::size_t j{}; j < s.outputs.size(); ++j)
      claim(s.outputs[j], std::format("{}/outputs/{}", compPath(1, i), j), g, true);
  }
  for (std::size_t i{}; i < m.mergers.size(); ++i) {
    const auto& s{m.mergers[i]};
    const u16 g{static_cast<u16>(c.offset[2] + i)};
    for (std::size_t j{}; j < s.inputs.size(); ++j)
      claim(s.inputs[j], std::format("{}/inputs/{}", compPath(2, i), j), g, false);
    claim(s.output, compPath(2, i) + "/output", g, true);
  }
  for (std::size_t i{}; i < m.stations.size(); ++i) {
    const auto& s{m.stations[i]};
    const u16 g{static_cast<u16>(c.offset[3] + i)};
    for (std::size_t j{}; j < s.inputs.size(); ++j)
      claim(s.inputs[j], std::format("{}/inputs/{}", compPath(3, i), j), g, false);
    claim(s.output, compPath(3, i) + "/output", g, true);
  }
  for (std::size_t i{}; i < m.sinks.size(); ++i) {
    const auto& s{m.sinks[i]};
    const u16 g{static_cast<u16>(c.offset[4] + i)};
    for (std::size_t j{}; j < s.inputs.size(); ++j)
      claim(s.inputs[j], std::format("{}/inputs/{}", compPath(4, i), j), g, false);
  }

  // Step 3: agreement.
  for (std::size_t i{}; i < nb; ++i) {
    if (!ok[i])
      continue;
    const std::string p{compPath(5, i)};
    const auto& b{m.belts[i]};
    if (c.producerOf[i] == noIndex)
      c.d.add(IssueCode::BeltNotListedByProducer, p + "/from",
              std::format("'{}' does not list belt '{}' as its output", b.from, b.id));
    else if (c.producerOf[i] != fromNode[i])
      c.d.add(IssueCode::BeltEndpointMismatch, p + "/from",
              std::format("belt '{}' names '{}' but '{}' lists it", b.id, b.from,
                          c.nodeId(c.producerOf[i])));
    if (c.consumerOf[i] == noIndex)
      c.d.add(IssueCode::BeltNotListedByConsumer, p + "/to",
              std::format("'{}' does not list belt '{}' as an input", b.to, b.id));
    else if (c.consumerOf[i] != toNode[i])
      c.d.add(IssueCode::BeltEndpointMismatch, p + "/to",
              std::format("belt '{}' names '{}' but '{}' lists it", b.id, b.to,
                          c.nodeId(c.consumerOf[i])));
  }
  if (!c.d.empty())
    return;

  // Step 4: adjacency, port order preserved.
  c.inBelts.assign(c.nNodes, {});
  c.outBelts.assign(c.nNodes, {});
  auto beltIdx{[&](const std::string& id) { return c.compMap.at(id).index; }};
  for (std::size_t i{}; i < m.sources.size(); ++i)
    c.outBelts[c.offset[0] + i].push_back(beltIdx(m.sources[i].output));
  for (std::size_t i{}; i < m.splitters.size(); ++i) {
    c.inBelts[c.offset[1] + i].push_back(beltIdx(m.splitters[i].input));
    for (const auto& o : m.splitters[i].outputs)
      c.outBelts[c.offset[1] + i].push_back(beltIdx(o));
  }
  for (std::size_t i{}; i < m.mergers.size(); ++i) {
    for (const auto& in : m.mergers[i].inputs)
      c.inBelts[c.offset[2] + i].push_back(beltIdx(in));
    c.outBelts[c.offset[2] + i].push_back(beltIdx(m.mergers[i].output));
  }
  for (std::size_t i{}; i < m.stations.size(); ++i) {
    for (const auto& in : m.stations[i].inputs)
      c.inBelts[c.offset[3] + i].push_back(beltIdx(in));
    c.outBelts[c.offset[3] + i].push_back(beltIdx(m.stations[i].output));
  }
  for (std::size_t i{}; i < m.sinks.size(); ++i)
    for (const auto& in : m.sinks[i].inputs)
      c.inBelts[c.offset[4] + i].push_back(beltIdx(in));
}

// ---------------------------------------------------------------------------
// P3: graph, levels, drain order, engine indices
// ---------------------------------------------------------------------------

void passGraph(Ctx& c) {
  const u16 n{c.nNodes};
  std::vector<u16> indeg(n);
  for (u16 g{}; g < n; ++g)
    indeg[g] = static_cast<u16>(c.inBelts[g].size());
  c.level.assign(n, 0);
  std::deque<u16> queue;
  for (u16 g{}; g < n; ++g)
    if (indeg[g] == 0)
      queue.push_back(g);
  std::vector<bool> inTopo(n, false);
  while (!queue.empty()) {
    const u16 g{queue.front()};
    queue.pop_front();
    c.topo.push_back(g);
    inTopo[g] = true;
    for (const u16 b : c.outBelts[g]) {
      const u16 cons{c.consumerOf[b]};
      c.level[cons] = std::max<u16>(c.level[cons], static_cast<u16>(c.level[g] + 1));
      if (--indeg[cons] == 0)
        queue.push_back(cons);
    }
  }
  if (c.topo.size() < n) {
    u16 start{};
    while (inTopo[start])
      ++start;
    // Walk producers until a node repeats.
    std::vector<u16> walk;
    std::vector<u16> viaBelt;
    std::vector<int> seenAt(n, -1);
    u16 g{start};
    while (seenAt[g] < 0) {
      seenAt[g] = static_cast<int>(walk.size());
      walk.push_back(g);
      u16 next{noIndex};
      u16 via{noIndex};
      for (const u16 b : c.inBelts[g])
        if (!inTopo[c.producerOf[b]]) {
          next = c.producerOf[b];
          via = b;
          break;
        }
      viaBelt.push_back(via);
      g = next;
    }
    // Cycle = walk[seenAt[g]..]; belts[i] runs from cyc[i + 1] (cyclically)
    // into cyc[i], so flow direction is descending i.
    const auto first{static_cast<std::size_t>(seenAt[g])};
    const std::vector<u16> cyc(walk.begin() + static_cast<std::ptrdiff_t>(first), walk.end());
    const std::vector<u16> belts(viaBelt.begin() + static_cast<std::ptrdiff_t>(first),
                                 viaBelt.end());
    const std::size_t len{cyc.size()};
    // Report from the cycle node with the lowest node id, in flow direction.
    const std::size_t lead{static_cast<std::size_t>(std::ranges::min_element(cyc) - cyc.begin())};
    std::string msg{"cycle: " + c.nodeId(cyc[lead])};
    for (std::size_t step{}; step < len; ++step) {
      const std::size_t from{(lead + len - step) % len};
      const std::size_t to{(from + len - 1) % len};
      msg += " -> " + c.m.belts[belts[to]].id + " -> " + c.nodeId(cyc[to]);
    }
    c.d.add(IssueCode::GraphCycle, c.nodePath(cyc[lead]), msg);
    return;
  }

  // Drain order.
  for (u16 i{}; i < c.m.sinks.size(); ++i)
    c.drainSeq.push_back(static_cast<u16>(c.offset[4] + i));
  u16 maxLevel{};
  for (u16 g{}; g < n; ++g)
    maxLevel = std::max(maxLevel, c.level[g]);
  for (int lv{maxLevel}; lv >= 0; --lv)
    for (const u8 k : {u8{3}, u8{2}, u8{1}})
      for (u16 g{c.offset[k]}; g < c.offset[k + 1]; ++g)
        if (c.level[g] == lv)
          c.drainSeq.push_back(g);
  for (u16 i{}; i < c.m.sources.size(); ++i)
    c.drainSeq.push_back(static_cast<u16>(c.offset[0] + i));
  c.drainPos.assign(n, 0);
  for (u16 p{}; p < c.drainSeq.size(); ++p)
    c.drainPos[c.drainSeq[p]] = p;

  // Engine indices: rank in drain order within the kind.
  c.engineIdx.assign(n, 0);
  std::array<u16, 5> counter{};
  for (const u16 g : c.drainSeq) {
    const u8 k{c.kindOfNode(g)};
    c.engineIdx[g] = (k == 0 || k == 4) ? c.modelOfNode(g) : counter[k]++;
  }

  // Belts: consumers in drain order, inputs in port order.
  c.beltEngine.assign(c.m.belts.size(), noIndex);
  for (const u16 g : c.drainSeq)
    for (const u16 b : c.inBelts[g]) {
      c.beltEngine[b] = static_cast<u16>(c.beltModel.size());
      c.beltModel.push_back(b);
    }
}

// ---------------------------------------------------------------------------
// P4: items, tags, operations
// ---------------------------------------------------------------------------

std::optional<Req> resolveReq(Ctx& c, const Requirement& r, const std::string& p) {
  const auto it{c.itemMap.find(r.itemId)};
  if (it == c.itemMap.end()) {
    c.d.add(IssueCode::UnknownItem, p + "/itemId", "'" + r.itemId + "' names no item");
    return std::nullopt;
  }
  Req q{static_cast<u8>(it->second + 1), 0};
  bool good{true};
  for (std::size_t k{}; k < r.tags.size(); ++k) {
    const auto t{c.tagMaps[it->second].find(r.tags[k])};
    if (t == c.tagMaps[it->second].end()) {
      c.d.add(IssueCode::UnknownTag, std::format("{}/tags/{}", p, k),
              std::format("item '{}' declares no tag '{}'", r.itemId, r.tags[k]));
      good = false;
    } else
      q.mask |= u64{1} << t->second;
  }
  return good ? std::optional{q} : std::nullopt;
}

std::optional<u64> resolveAdds(Ctx& c, const std::string& itemId,
                               const std::vector<std::string>& adds, const std::string& p) {
  const auto it{c.itemMap.find(itemId)};
  if (it == c.itemMap.end())
    return std::nullopt;
  u64 mask{};
  bool good{true};
  for (std::size_t k{}; k < adds.size(); ++k) {
    const auto t{c.tagMaps[it->second].find(adds[k])};
    if (t == c.tagMaps[it->second].end()) {
      c.d.add(IssueCode::UnknownTag, std::format("{}/adds/{}", p, k),
              std::format("item '{}' declares no tag '{}'", itemId, adds[k]));
      good = false;
    } else
      mask |= u64{1} << t->second;
  }
  return good ? std::optional{mask} : std::nullopt;
}

void passItems(Ctx& c) {
  const Model& m{c.m};
  auto consumes{[&](const std::vector<Requirement>& v, const std::string& p, OpInfo& op) {
    for (std::size_t k{}; k < v.size(); ++k)
      if (auto r{resolveReq(c, v[k], std::format("{}/consumes/{}", p, k))})
        op.consumes.push_back(*r);
  }};
  for (std::size_t i{}; i < m.transforms.size(); ++i) {
    const auto& t{m.transforms[i]};
    const std::string p{std::format("/operations/transform/{}", i)};
    OpInfo op{.kind = 0};
    const auto needs{resolveReq(c, t.needs, p + "/needs")};
    if (needs) {
      op.baseType = needs->type;
      op.needsMask = needs->mask;
    }
    const auto out{c.itemMap.find(t.output)};
    if (out == c.itemMap.end())
      c.d.add(IssueCode::UnknownItem, p + "/output", "'" + t.output + "' names no item");
    else {
      if (needs && out->second + 1 == needs->type)
        c.d.add(IssueCode::TransformSameType, p + "/output",
                "a transform must change the item type");
      op.keep = 0;
      op.set = u64{static_cast<u8>(out->second + 1)} << 56;
    }
    consumes(t.consumes, p, op);
    c.ops.push_back(std::move(op));
  }
  for (std::size_t i{}; i < m.tags.size(); ++i) {
    const auto& t{m.tags[i]};
    const std::string p{std::format("/operations/tag/{}", i)};
    OpInfo op{.kind = 1};
    if (const auto needs{resolveReq(c, t.needs, p + "/needs")}) {
      op.baseType = needs->type;
      op.needsMask = needs->mask;
    }
    op.set = resolveAdds(c, t.needs.itemId, t.adds, p).value_or(0);
    c.ops.push_back(std::move(op));
  }
  for (std::size_t i{}; i < m.attaches.size(); ++i) {
    const auto& t{m.attaches[i]};
    const std::string p{std::format("/operations/attach/{}", i)};
    OpInfo op{.kind = 2};
    if (const auto needs{resolveReq(c, t.needs, p + "/needs")}) {
      op.baseType = needs->type;
      op.needsMask = needs->mask;
    }
    consumes(t.consumes, p, op);
    op.set = resolveAdds(c, t.needs.itemId, t.adds, p).value_or(0);
    c.ops.push_back(std::move(op));
  }
  for (std::size_t i{}; i < m.sources.size(); ++i) {
    const auto it{c.itemMap.find(m.sources[i].itemId)};
    if (it == c.itemMap.end()) {
      c.d.add(IssueCode::UnknownItem, compPath(0, i) + "/itemId",
              "'" + m.sources[i].itemId + "' names no item");
      c.sourceWord.push_back(0);
    } else
      c.sourceWord.push_back(u64{static_cast<u8>(it->second + 1)} << 56);
  }
  for (std::size_t s{}; s < m.stations.size(); ++s)
    for (std::size_t j{}; j < m.stations[s].ops.size(); ++j)
      if (!c.opMap.contains(m.stations[s].ops[j].opId))
        c.d.add(IssueCode::UnknownOperation,
                std::format("{}/ops/{}/opId", compPath(3, s), j),
                "'" + m.stations[s].ops[j].opId + "' names no operation");
  std::optional<Req> first;
  std::size_t firstIdx{};
  bool mismatch{false};
  for (std::size_t i{}; i < m.sinks.size(); ++i) {
    const std::string p{compPath(4, i) + "/needs"};
    const auto r{resolveReq(c, m.sinks[i].needs, p)};
    if (!r)
      continue;
    if (!first) {
      first = r;
      firstIdx = i;
    } else if (!(*first == *r) && !mismatch) {
      c.d.add(IssueCode::SinkMismatch, p,
              std::format("sink '{}' needs a different final item than '{}'",
                          m.sinks[i].id, m.sinks[firstIdx].id));
      mismatch = true;
    }
  }
  if (first)
    c.finalReq = *first;
}

// ---------------------------------------------------------------------------
// P5: station recipes
// ---------------------------------------------------------------------------

std::size_t flatOp(const Ctx& c, OpRef r) {
  switch (r.kind) {
  case 0: return r.index;
  case 1: return c.m.transforms.size() + r.index;
  default: return c.m.transforms.size() + c.m.tags.size() + r.index;
  }
}

void passRecipes(Ctx& c) {
  for (std::size_t s{}; s < c.m.stations.size(); ++s) {
    const auto& st{c.m.stations[s]};
    Recipe rc;
    u8 cur{};
    u64 guaranteed{};
    u64 required{};
    bool transformed{false};
    std::vector<Req> consumed;
    for (std::size_t i{}; i < st.ops.size(); ++i) {
      const std::string p{std::format("{}/ops/{}", compPath(3, s), i)};
      const OpInfo& o{c.ops[flatOp(c, c.opMap.at(st.ops[i].opId))]};
      if (i == 0)
        cur = o.baseType;
      else if (o.baseType != cur) {
        c.d.add(IssueCode::RecipeTypeMismatch, p,
                std::format("operation '{}' works on '{}' but the item is '{}' here",
                            st.ops[i].opId, c.m.items[o.baseType - 1].id,
                            c.m.items[cur - 1].id));
        continue;
      }
      if (const u64 missing{o.needsMask & ~guaranteed}; missing != 0) {
        if (!transformed)
          required |= missing;
        else
          c.d.add(IssueCode::RecipeUnsatisfiable, p,
                  std::format("operation '{}' needs a tag that nothing adds after the transform",
                              st.ops[i].opId));
      }
      for (const auto& r : o.consumes)
        consumed.push_back(r);
      if (o.kind == 0) {
        cur = static_cast<u8>(o.set >> 56);
        guaranteed = 0;
        transformed = true;
      } else
        guaranteed |= o.set;
      // Compose effects: keep = keepA & keepB, set = (setA & keepB) | setB.
      rc.set = (rc.set & o.keep) | o.set;
      rc.keep &= o.keep;
    }
    const u8 startType{st.ops.empty()
                           ? u8{0}
                           : c.ops[flatOp(c, c.opMap.at(st.ops[0].opId))].baseType};
    rc.slots.push_back(Req{startType, required});
    for (const auto& r : consumed)
      rc.slots.push_back(r);
    if (rc.slots.size() > maxSlotsPerStation)
      c.d.add(IssueCode::TooManySlots, compPath(3, s) + "/ops",
              std::format("station needs {} slots, at most {}", rc.slots.size(),
                          maxSlotsPerStation));
    c.recipes.push_back(std::move(rc));
  }
}

// ---------------------------------------------------------------------------
// P6: states and routing
// ---------------------------------------------------------------------------

using Bits = std::vector<u64>;

bool test(const Bits& b, std::size_t i) { return (b[i >> 6] >> (i & 63)) & 1; }
void setBit(Bits& b, std::size_t i) { b[i >> 6] |= u64{1} << (i & 63); }

bool passStates(Ctx& c) {
  const std::size_t nb{c.m.belts.size()};
  std::unordered_map<u64, u16> wordId;
  bool overflow{false};
  auto idOf{[&](u64 w) -> u16 {
    if (const auto it{wordId.find(w)}; it != wordId.end())
      return it->second;
    if (c.words.size() >= maxStates) {
      overflow = true;
      return noIndex;
    }
    const auto id{static_cast<u16>(c.words.size())};
    c.words.push_back(w);
    wordId.emplace(w, id);
    return id;
  }};

  // Step 1: over-approximation.
  std::vector<std::vector<u16>> over(nb);
  auto addTo{[](std::vector<u16>& v, u16 s) {
    if (std::ranges::find(v, s) == v.end())
      v.push_back(s);
  }};
  for (const u16 g : c.topo) {
    const u8 k{c.kindOfNode(g)};
    std::vector<u16> in;
    for (const u16 b : c.inBelts[g])
      for (const u16 s : over[b])
        addTo(in, s);
    std::ranges::sort(in);
    if (k == 0) {
      addTo(over[c.outBelts[g][0]], idOf(c.sourceWord[c.modelOfNode(g)]));
    } else if (k == 1 || k == 2) {
      for (const u16 b : c.outBelts[g])
        for (const u16 s : in)
          addTo(over[b], s);
    } else if (k == 3) {
      const Recipe& rc{c.recipes[c.modelOfNode(g)]};
      for (const u16 s : in) {
        const u64 w{c.words[s]};
        if (rc.slots[0].matches(w)) {
          const u16 o{idOf((w & rc.keep) | rc.set)};
          if (o != noIndex)
            addTo(over[c.outBelts[g][0]], o);
        }
      }
    }
    if (overflow) {
      c.d.add(IssueCode::TooManyStates, "/nodes",
              std::format("the line produces more than {} distinct item states", maxStates));
      return false;
    }
  }

  const std::size_t nu{c.words.size()};
  const std::size_t nw{(nu + 63) / 64};
  c.useful.assign(nb, Bits(nw, 0));
  c.arrive.assign(nb, Bits(nw, 0));

  // Per-station match bits and mapped states over U.
  const std::size_t nst{c.m.stations.size()};
  c.matchOld.assign(nst, std::vector<u8>(nu, 0));
  c.mapOld.assign(nst, std::vector<u16>(nu, noIndex));
  for (std::size_t s{}; s < nst; ++s) {
    const Recipe& rc{c.recipes[s]};
    for (std::size_t u{}; u < nu; ++u) {
      const u64 w{c.words[u]};
      u8 bits{};
      for (std::size_t k{}; k < rc.slots.size(); ++k)
        if (rc.slots[k].matches(w))
          bits |= static_cast<u8>(1u << k);
      c.matchOld[s][u] = bits;
      if (bits & 1) {
        const auto it{wordId.find((w & rc.keep) | rc.set)};
        if (it != wordId.end())
          c.mapOld[s][u] = it->second;
      }
    }
  }

  // Step 2: usefulness, reverse topological order.
  for (auto it{c.topo.rbegin()}; it != c.topo.rend(); ++it) {
    const u16 g{*it};
    const u8 k{c.kindOfNode(g)};
    if (k == 4) {
      for (const u16 b : c.inBelts[g])
        for (std::size_t u{}; u < nu; ++u)
          if (c.finalReq.matches(c.words[u]))
            setBit(c.useful[b], u);
    } else if (k == 1) {
      Bits acc(nw, 0);
      for (const u16 b : c.outBelts[g])
        for (std::size_t i{}; i < nw; ++i)
          acc[i] |= c.useful[b][i];
      c.useful[c.inBelts[g][0]] = acc;
    } else if (k == 2) {
      for (const u16 b : c.inBelts[g])
        c.useful[b] = c.useful[c.outBelts[g][0]];
    } else if (k == 3) {
      const std::size_t s{c.modelOfNode(g)};
      const Bits& out{c.useful[c.outBelts[g][0]]};
      Bits acc(nw, 0);
      for (std::size_t u{}; u < nu; ++u) {
        const u8 bits{c.matchOld[s][u]};
        const bool base{(bits & 1) && c.mapOld[s][u] != noIndex && test(out, c.mapOld[s][u])};
        if ((bits & ~1u) || base)
          setBit(acc, u);
      }
      for (const u16 b : c.inBelts[g])
        c.useful[b] = acc;
    }
  }

  // Step 3: restricted forward pass.
  for (const u16 g : c.topo) {
    const u8 k{c.kindOfNode(g)};
    Bits in(nw, 0);
    for (const u16 b : c.inBelts[g])
      for (std::size_t i{}; i < nw; ++i)
        in[i] |= c.arrive[b][i];
    if (k == 0) {
      setBit(c.arrive[c.outBelts[g][0]], wordId.at(c.sourceWord[c.modelOfNode(g)]));
    } else if (k == 1 || k == 2) {
      for (const u16 b : c.outBelts[g])
        for (std::size_t i{}; i < nw; ++i)
          c.arrive[b][i] = in[i] & c.useful[b][i];
    } else if (k == 3) {
      const std::size_t s{c.modelOfNode(g)};
      const u16 ob{c.outBelts[g][0]};
      for (std::size_t u{}; u < nu; ++u)
        if (test(in, u) && (c.matchOld[s][u] & 1) && c.mapOld[s][u] != noIndex &&
            test(c.useful[ob], c.mapOld[s][u]))
          setBit(c.arrive[ob], c.mapOld[s][u]);
    }
  }

  // Step 4: every arriving state must be useful.
  for (std::size_t b{}; b < nb; ++b)
    for (std::size_t u{}; u < nu; ++u)
      if (test(c.arrive[b], u) && !test(c.useful[b], u)) {
        c.d.add(IssueCode::UnroutableState, compPath(5, b),
                std::format("'{}' can arrive on belt '{}' but '{}' cannot use it",
                            c.describe(c.words[u]), c.m.belts[b].id,
                            c.nodeId(c.consumerOf[b])));
        break;
      }

  // Step 5: without issues, a final state must reach a sink (Specs §4.7).
  if (c.d.empty()) {
    bool reached{false};
    for (std::size_t i{}; i < c.m.sinks.size() && !reached; ++i)
      for (const u16 b : c.inBelts[c.offset[4] + i])
        for (std::size_t u{}; u < nu; ++u)
          if (test(c.arrive[b], u) && c.finalReq.matches(c.words[u]))
            reached = true;
    if (!reached) {
      c.d.add(IssueCode::SinkUnreachable, "/nodes/sink",
              "no unit that satisfies the sinks' requirement can reach a sink");
      return false;
    }
  }

  // Slot candidates must exist (Specs §4.7 step 6).
  for (std::size_t s{}; s < nst; ++s) {
    const u16 g{static_cast<u16>(c.offset[3] + s)};
    const Recipe& rc{c.recipes[s]};
    const u16 ob{c.outBelts[g][0]};
    for (std::size_t k{}; k < rc.slots.size(); ++k) {
      bool any{false};
      for (const u16 b : c.inBelts[g])
        for (std::size_t u{}; u < nu && !any; ++u) {
          if (!test(c.arrive[b], u) || !((c.matchOld[s][u] >> k) & 1))
            continue;
          if (k == 0 && !(c.mapOld[s][u] != noIndex && test(c.useful[ob], c.mapOld[s][u])))
            continue;
          any = true;
        }
      if (!any) {
        c.d.add(IssueCode::SlotUnsatisfiable, compPath(3, s) + "/inputs",
                std::format("no input of station '{}' can supply slot {} ({})",
                            c.m.stations[s].id, k,
                            c.describe(rc.slots[k].expected())));
        break;
      }
    }
  }
  if (!c.d.empty())
    return false;

  // Step 6: renumber by first appearance.
  c.newId.assign(nu, noIndex);
  for (const u16 g : c.topo)
    for (const u16 b : c.outBelts[g])
      for (std::size_t u{}; u < nu; ++u)
        if (test(c.arrive[b], u) && c.newId[u] == noIndex) {
          c.newId[u] = static_cast<u16>(c.oldOf.size());
          c.oldOf.push_back(static_cast<u16>(u));
        }
  return true;
}

// ---------------------------------------------------------------------------
// P7: run settings, durations, warnings
// ---------------------------------------------------------------------------

RunConfig passRun(Ctx& c) {
  const RunSettings& r{c.m.run};
  RunConfig rc;
  if (r.warmup > r.horizon / 2)
    c.d.add(IssueCode::WarmupTooLong, "/run/warmup",
            std::format("warm-up {} exceeds half the horizon ({})", r.warmup, r.horizon / 2));
  rc.seed = r.seed;
  rc.replications = r.replications;
  rc.horizon = r.horizon;
  rc.warmupTicks = r.warmup;
  rc.windowTicks = r.horizon - std::min(r.warmup, r.horizon);
  rc.bucketWidth = (r.horizon + maxBuckets - 1) / maxBuckets;
  rc.bucketCount = static_cast<u16>((r.horizon + rc.bucketWidth - 1) / rc.bucketWidth);
  rc.firstMeasuredBucket = static_cast<u16>((r.warmup + rc.bucketWidth - 1) / rc.bucketWidth);
  rc.confidence = r.confidence;
  rc.confidenceIndex = r.confidence == 90 ? 0 : (r.confidence == 95 ? 1 : 2);
  return rc;
}

std::vector<Warning> warningsFor(const Model& m) {
  std::vector<Warning> out;
  for (std::size_t s{}; s < m.stations.size(); ++s)
    for (std::size_t j{}; j < m.stations[s].ops.size(); ++j) {
      const auto& op{m.stations[s].ops[j]};
      const std::string p{std::format("{}/ops/{}", compPath(3, s), j)};
      const auto d{makeDuration(op.dist, op.mean, op.sd)};
      if (d.kind != DurKind::Constant) {
        const double eff{effectiveMean(d)};
        if (std::abs(eff - op.mean) > 0.01 * op.mean && out.size() < maxIssues)
          out.push_back({WarningCode::MeanShift, p,
                         std::format("truncation moves the mean from {} to {:.1f} ticks",
                                     op.mean, eff)});
      }
      if (op.dist == Dist::Normal && op.sd * 10ull > op.mean * 3ull && out.size() < maxIssues)
        out.push_back({WarningCode::HighCvNormal, p,
                       std::format("sd {} is above 0.3 x mean {}; consider 'lognormal'",
                                   op.sd, op.mean)});
    }
  return out;
}

// ---------------------------------------------------------------------------
// P8: assembly
// ---------------------------------------------------------------------------

u32 align64(u32 x) { return (x + 63u) & ~63u; }

RunStateLayout layoutFor(const Compiled& k, const RunConfig& rc) {
  RunStateLayout L;
  u32 off{};
  auto take{[&](u32& field, std::size_t bytes) {
    field = off;
    off = align64(static_cast<u32>(off + bytes));
  }};
  L.timerCount = (static_cast<u32>(k.nStations) + k.nBelts + 15u) & ~15u;
  L.heapCap = std::max<u32>(2u * L.timerCount, 16u);
  L.dirtyWords = (static_cast<u32>(k.nNodes) + 63u) / 64u;
  L.rowBytes = 24u + 20u * k.nStations + 40u * k.nBelts;
  const std::size_t ns{k.nStations};
  const std::size_t slots{ns * k.maxSlots};
  take(L.control, sizeof(ControlBlock));
  take(L.timers, 4u * L.timerCount);
  take(L.dirty, 8u * L.dirtyWords);
  take(L.laneTime, 4u * k.laneTotal);
  take(L.laneItem, 8u * k.laneTotal);
  take(L.occMask, 8u * k.nBelts);
  take(L.slotItem, 8u * slots);
  take(L.slotMask, ns);
  take(L.outItem, 8u * ns);
  take(L.stFlags, ns);
  take(L.rrPtr, slots);
  take(L.spRR, k.nSplitters);
  take(L.spDraw, 8u * k.nSplitters);
  take(L.spRouted, 128u * k.nSplitters);
  take(L.mgRR, k.nMergers);
  take(L.srcCreated, 8u * k.nSources);
  take(L.sinkCompleted, 8u * k.nSinks);
  take(L.beltStats, sizeof(BeltStats) * k.nBelts);
  take(L.stationStats, sizeof(StationStats) * ns);
  take(L.snapBelt, sizeof(BeltStats) * k.nBelts);
  take(L.snapStation, sizeof(StationStats) * ns);
  take(L.snapRouted, 128u * k.nSplitters);
  take(L.snapSrc, 8u * k.nSources);
  take(L.snapSink, 8u * k.nSinks);
  take(L.series, std::size_t{L.rowBytes} * rc.bucketCount);
  take(L.live, k.nNodes);
  take(L.worklist, 2u * k.nNodes);
  take(L.heap, 8u * L.heapCap);
  L.total = off;
  return L;
}

void assemble(Ctx& c, Compilation& out) {
  const Model& m{c.m};
  Compiled& k{out.compiled};
  Names& nm{out.names};
  k.nSources = static_cast<u16>(m.sources.size());
  k.nSplitters = static_cast<u16>(m.splitters.size());
  k.nMergers = static_cast<u16>(m.mergers.size());
  k.nStations = static_cast<u16>(m.stations.size());
  k.nSinks = static_cast<u16>(m.sinks.size());
  k.nBelts = static_cast<u16>(m.belts.size());
  k.nNodes = c.nNodes;
  k.nStates = static_cast<u16>(c.oldOf.size());
  const std::size_t S{k.nStates};

  // Names and engine maps.
  for (const auto& it : m.items) {
    nm.items.push_back(it.id);
    nm.tags.push_back(it.tags);
  }
  const std::array<std::size_t, 6> counts{m.sources.size(), m.splitters.size(), m.mergers.size(),
                                          m.stations.size(), m.sinks.size(), m.belts.size()};
  for (std::size_t kind{}; kind < 6; ++kind) {
    nm.ids[kind].resize(counts[kind]);
    nm.modelOf[kind].resize(counts[kind]);
    nm.engineOf[kind].resize(counts[kind]);
  }
  auto compId{[&](std::size_t kind, std::size_t i) -> const std::string& {
    switch (kind) {
    case 0: return m.sources[i].id;
    case 1: return m.splitters[i].id;
    case 2: return m.mergers[i].id;
    case 3: return m.stations[i].id;
    case 4: return m.sinks[i].id;
    default: return m.belts[i].id;
    }
  }};
  for (u16 g{}; g < c.nNodes; ++g) {
    const u8 kind{c.kindOfNode(g)};
    const u16 mi{c.modelOfNode(g)};
    const u16 e{c.engineIdx[g]};
    nm.engineOf[kind][mi] = e;
    nm.modelOf[kind][e] = mi;
    nm.ids[kind][e] = compId(kind, mi);
  }
  for (u16 b{}; b < k.nBelts; ++b) {
    const u16 e{c.beltEngine[b]};
    nm.engineOf[5][b] = e;
    nm.modelOf[5][e] = b;
    nm.ids[5][e] = m.belts[b].id;
  }
  auto nodeRef{[&](u16 g) { return Ref{c.kindOfNode(g), c.engineIdx[g]}; }};
  auto engNode{[&](u8 kind, u16 e) { return static_cast<u16>(c.offset[kind] + nm.modelOf[kind][e]); }};
  auto engBelt{[&](u16 modelBelt) { return c.beltEngine[modelBelt]; }};

  // Drain order.
  k.nodeOfPos.resize(c.nNodes);
  k.levelOfPos.resize(c.nNodes);
  for (u16 p{}; p < c.nNodes; ++p) {
    const u16 g{c.drainSeq[p]};
    k.nodeOfPos[p] = static_cast<u16>((u16{c.kindOfNode(g)} << 12) | c.engineIdx[g]);
    k.levelOfPos[p] = c.level[g];
  }
  auto drains{[&](u8 kind, std::vector<u16>& v, std::size_t n) {
    v.resize(n);
    for (u16 e{}; e < n; ++e)
      v[e] = c.drainPos[engNode(kind, e)];
  }};
  drains(0, k.srcDrain, k.nSources);
  drains(1, k.spDrain, k.nSplitters);
  drains(2, k.mgDrain, k.nMergers);
  drains(3, k.stDrain, k.nStations);
  drains(4, k.skDrain, k.nSinks);

  // Stations (needed before belts for feedSlots).
  const std::size_t nst{k.nStations};
  k.maxSlots = 1;
  for (const auto& rc : c.recipes)
    k.maxSlots = std::max<u8>(k.maxSlots, static_cast<u8>(rc.slots.size()));
  k.stFirstIn.resize(nst);
  k.stInCount.resize(nst);
  k.stOutBelt.resize(nst);
  k.stSlotCount.resize(nst);
  k.stPadMask.resize(nst);
  k.stPolicy.resize(nst);
  k.stSlotCand.assign(nst * 8, 0);
  k.stSlotType.assign(nst * 8, 0);
  k.stSlotTags.assign(nst * 8, 0);
  k.stDurFirst.resize(nst);
  k.stDurCount.resize(nst);
  k.stAllConst.resize(nst);
  k.stConstTotal.resize(nst);
  k.stAccept.assign(nst * S, 0);
  k.stOutState.assign(nst * S, noIndex);
  for (u16 e{}; e < nst; ++e) {
    const u16 g{engNode(3, e)};
    const u16 s{c.modelOfNode(g)};
    const Station& st{m.stations[s]};
    const Recipe& rc{c.recipes[s]};
    const u16 ob{c.outBelts[g][0]};
    k.stFirstIn[e] = engBelt(c.inBelts[g][0]);
    k.stInCount[e] = static_cast<u8>(c.inBelts[g].size());
    k.stOutBelt[e] = engBelt(ob);
    k.stSlotCount[e] = static_cast<u8>(rc.slots.size());
    k.stPadMask[e] = static_cast<u8>((0xFFu << rc.slots.size()) & 0xFFu);
    k.stPolicy[e] = static_cast<u8>(st.policy);
    for (std::size_t sl{}; sl < rc.slots.size(); ++sl) {
      k.stSlotType[e * 8 + sl] = rc.slots[sl].type;
      k.stSlotTags[e * 8 + sl] = rc.slots[sl].mask;
    }
    for (u16 ns{}; ns < S; ++ns) {
      const u16 u{c.oldOf[ns]};
      u8 bits{static_cast<u8>(c.matchOld[s][u] & ~1u)};
      const u16 mapped{c.mapOld[s][u]};
      if ((c.matchOld[s][u] & 1) && mapped != noIndex && test(c.useful[ob], mapped) &&
          c.newId[mapped] != noIndex) {
        bits |= 1;
        k.stOutState[e * S + ns] = c.newId[mapped];
      }
      k.stAccept[e * S + ns] = bits;
    }
    for (std::size_t p{}; p < c.inBelts[g].size(); ++p) {
      const Bits& arr{c.arrive[c.inBelts[g][p]]};
      for (u16 ns{}; ns < S; ++ns)
        if (test(arr, c.oldOf[ns]))
          for (std::size_t sl{}; sl < rc.slots.size(); ++sl)
            if ((k.stAccept[e * S + ns] >> sl) & 1)
              k.stSlotCand[e * 8 + sl] |= static_cast<u16>(1u << p);
    }
    // Durations.
    k.stDurFirst[e] = static_cast<u32>(k.durations.size());
    k.stDurCount[e] = static_cast<u8>(st.ops.size());
    bool allConst{true};
    u32 constTotal{};
    for (std::size_t j{}; j < st.ops.size(); ++j) {
      const auto& op{st.ops[j]};
      DurEntry d{.params = makeDuration(op.dist, op.mean, op.sd),
                 .streamKey = streamKey(1, s, j)};
      d.effectiveMean = effectiveMean(d.params);
      if (d.params.kind == DurKind::Constant)
        constTotal += op.mean;
      else
        allConst = false;
      k.durations.push_back(d);
    }
    k.stAllConst[e] = allConst ? 1 : 0;
    k.stConstTotal[e] = constTotal;
  }

  // Belts in engine order.
  const std::size_t nb{k.nBelts};
  k.beltTravel.resize(nb);
  k.beltCap.resize(nb);
  k.beltLaneWidth.resize(nb);
  k.beltLaneOffset.resize(nb);
  k.beltProducerDrain.resize(nb);
  k.beltConsumerDrain.resize(nb);
  k.beltConsumerStation.resize(nb);
  k.beltFeedSlots.resize(nb);
  k.beltPos.resize(nb);
  k.beltProducer.resize(nb);
  k.beltConsumer.resize(nb);
  u32 lanes{};
  for (u16 e{}; e < nb; ++e) {
    const u16 b{c.beltModel[e]};
    const u16 prod{c.producerOf[b]};
    const u16 cons{c.consumerOf[b]};
    k.beltTravel[e] = m.belts[b].travelTime;
    k.beltCap[e] = m.belts[b].capacity;
    k.beltLaneWidth[e] = static_cast<u8>((m.belts[b].capacity + 7u) & ~7u);
    k.beltLaneOffset[e] = lanes;
    lanes += k.beltLaneWidth[e];
    k.beltProducerDrain[e] = c.drainPos[prod];
    k.beltConsumerDrain[e] = c.drainPos[cons];
    k.beltProducer[e] = nodeRef(prod);
    k.beltConsumer[e] = nodeRef(cons);
    const auto& ins{c.inBelts[cons]};
    const auto pos{static_cast<u8>(std::ranges::find(ins, b) - ins.begin())};
    k.beltPos[e] = pos;
    if (c.kindOfNode(cons) == 3) {
      const u16 se{c.engineIdx[cons]};
      k.beltConsumerStation[e] = se;
      u8 feed{};
      for (std::size_t sl{}; sl < 8; ++sl)
        if ((k.stSlotCand[se * 8 + sl] >> pos) & 1)
          feed |= static_cast<u8>(1u << sl);
      k.beltFeedSlots[e] = feed;
    } else {
      k.beltConsumerStation[e] = noIndex;
      k.beltFeedSlots[e] = 0;
    }
  }
  k.laneTotal = lanes;

  // Sources.
  k.srcOutBelt.resize(k.nSources);
  k.srcState.resize(k.nSources);
  for (u16 e{}; e < k.nSources; ++e) {
    const u16 g{engNode(0, e)};
    k.srcOutBelt[e] = engBelt(c.outBelts[g][0]);
    // Sources are seeded in Step 1, so their word is in U.
    const auto u{std::ranges::find(c.words, c.sourceWord[c.modelOfNode(g)]) - c.words.begin()};
    k.srcState[e] = c.newId[static_cast<std::size_t>(u)];
  }

  // Splitters.
  k.spInBelt.resize(k.nSplitters);
  k.spOutFirst.resize(k.nSplitters);
  k.spOutCount.resize(k.nSplitters);
  k.spPolicy.resize(k.nSplitters);
  k.spStreamKey.resize(k.nSplitters);
  k.spValidOut.assign(std::size_t{k.nSplitters} * S, 0);
  for (u16 e{}; e < k.nSplitters; ++e) {
    const u16 g{engNode(1, e)};
    const u16 mi{c.modelOfNode(g)};
    k.spInBelt[e] = engBelt(c.inBelts[g][0]);
    k.spOutFirst[e] = static_cast<u16>(k.spOutBelts.size());
    k.spOutCount[e] = static_cast<u8>(c.outBelts[g].size());
    for (const u16 b : c.outBelts[g])
      k.spOutBelts.push_back(engBelt(b));
    k.spPolicy[e] = static_cast<u8>(m.splitters[mi].policy);
    k.spStreamKey[e] = streamKey(2, mi, 0);
    for (u16 ns{}; ns < S; ++ns) {
      u16 bits{};
      for (std::size_t j{}; j < c.outBelts[g].size(); ++j)
        if (test(c.useful[c.outBelts[g][j]], c.oldOf[ns]))
          bits |= static_cast<u16>(1u << j);
      k.spValidOut[e * S + ns] = bits;
    }
  }

  // Mergers.
  k.mgFirstIn.resize(k.nMergers);
  k.mgInCount.resize(k.nMergers);
  k.mgOutBelt.resize(k.nMergers);
  k.mgPolicy.resize(k.nMergers);
  for (u16 e{}; e < k.nMergers; ++e) {
    const u16 g{engNode(2, e)};
    k.mgFirstIn[e] = engBelt(c.inBelts[g][0]);
    k.mgInCount[e] = static_cast<u8>(c.inBelts[g].size());
    k.mgOutBelt[e] = engBelt(c.outBelts[g][0]);
    k.mgPolicy[e] = static_cast<u8>(m.mergers[c.modelOfNode(g)].policy);
  }

  // Sinks.
  k.skFirstIn.resize(k.nSinks);
  k.skInCount.resize(k.nSinks);
  for (u16 e{}; e < k.nSinks; ++e) {
    const u16 g{engNode(4, e)};
    k.skFirstIn[e] = engBelt(c.inBelts[g][0]);
    k.skInCount[e] = static_cast<u8>(c.inBelts[g].size());
  }

  // States.
  k.finalState.resize(S);
  k.stateType.resize(S);
  k.stateTags.resize(S);
  for (u16 ns{}; ns < S; ++ns) {
    const u64 w{c.words[c.oldOf[ns]]};
    k.finalState[ns] = c.finalReq.matches(w) ? 1 : 0;
    k.stateType[ns] = static_cast<u8>(w >> 56);
    k.stateTags[ns] = w & ((u64{1} << 56) - 1);
  }

  // Layout and memory estimate.
  k.layout = layoutFor(k, out.run);
  MemoryEstimate& me{out.memory};
  me.runStateBytes = k.layout.total;
  u64 metrics{5u + k.nSources + k.nSinks + 11ull * k.nBelts};
  for (u16 e{}; e < k.nSplitters; ++e) metrics += k.spOutCount[e];
  for (u16 e{}; e < k.nMergers; ++e) metrics += k.mgInCount[e];
  for (u16 e{}; e < nst; ++e) metrics += 6u + 2u * k.stSlotCount[e];
  me.metricCount = metrics;
  me.foldedBytes = 8 * metrics + 16;
  const u64 q{2u + 5ull * nst + 7ull * nb};
  me.seriesAccBytes = 24 * q * out.run.bucketCount;
  me.rankingBytes = 8ull * out.run.replications * (nst + nb);
  const u64 numbers{2ull * out.run.bucketCount *
                        (3 * nst + (nst + nb) + nb + nb + (nb + nst) + 2) +
                    out.run.replications};
  me.reportBytes = 16 * numbers + 2048ull * (nst + nb + k.nSources + k.nSinks +
                                             k.nSplitters + k.nMergers) + 65536;
}

void assertDistinctStreams(const Compiled& k) {
  std::vector<u64> keys;
  for (const auto& d : k.durations)
    keys.push_back(d.streamKey);
  for (const u64 key : k.spStreamKey)
    keys.push_back(key);
  std::ranges::sort(keys);
  // Keys are a bijection of distinct inputs, so they never collide.
  if (std::ranges::adjacent_find(keys) != keys.end())
    std::terminate();
}

} // namespace

std::uint16_t Compiled::drainOf(Ref r) const noexcept {
  switch (static_cast<NodeKind>(r.kind)) {
  case NodeKind::Source: return srcDrain[r.index];
  case NodeKind::Splitter: return spDrain[r.index];
  case NodeKind::Merger: return mgDrain[r.index];
  case NodeKind::Station: return stDrain[r.index];
  case NodeKind::Sink: return skDrain[r.index];
  }
  return noIndex;
}

std::expected<Compilation, Diagnostics> compile(const Model& model) {
  Diagnostics d;
  passLimits(model, d);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  Ctx c{.m = model, .d = d};
  passNames(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  passPorts(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  passGraph(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  passItems(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  passRecipes(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  if (!passStates(c) || !d.empty())
    return std::unexpected{std::move(d)};
  Compilation out;
  out.run = passRun(c);
  if (!d.empty())
    return std::unexpected{std::move(d)};
  out.warnings = warningsFor(model);
  assemble(c, out);
  assertDistinctStreams(out.compiled);
  return out;
}

} // namespace LS
