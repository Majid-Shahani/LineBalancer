/// @file modelGen.hpp
/// @brief Seeded valid-by-construction `LS::Model` generator (Specs §13.5),
///        JSON v2 serializer for round-trip checks, ID renamer for L4 #8, and
///        sized-line builder for L7 §6.8 benchmarks.
///        Include after `import LineSimulator;`, `import nlohmann.json;`, `import std;`.
#pragma once

namespace lbgen {

struct GenOptions {
  std::uint32_t minStages{1};
  std::uint32_t maxStages{5};
  std::uint32_t horizon{40000};
  std::uint16_t replications{1};
  bool allowExponential{false};
  bool shuffleArrays{true};
};

/// Simple deterministic PRNG for model generation (independent of simulator RNG).
struct Prng {
  std::uint64_t s;
  explicit Prng(std::uint64_t seed) : s{seed ? seed : 0x9E3779B97F4A7C15ull} {}
  std::uint64_t next() noexcept {
    std::uint64_t z{s += 0x9E3779B97F4A7C15ull};
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  std::uint32_t range(std::uint32_t lo, std::uint32_t hi) noexcept {
    return lo + static_cast<std::uint32_t>(next() % (hi - lo + 1));
  }
  bool coin(std::uint32_t num = 1, std::uint32_t den = 2) noexcept {
    return (next() % den) < num;
  }
  template <typename T>
  void shuffle(std::vector<T>& v) {
    for (std::size_t i{v.size()}; i > 1; --i)
      std::swap(v[i - 1], v[static_cast<std::size_t>(next() % i)]);
  }
};

inline LS::Model generateModel(std::uint64_t seed, GenOptions opt = {}) {
  Prng rng{seed};
  LS::Model m;
  m.version = LS::kSchemaVersion;

  std::uint32_t itemSeq{}, opSeq{}, compSeq{}, beltSeq{}, tagSeq{};
  auto newItem{[&](std::string prefix) -> std::size_t {
    const std::size_t idx{m.items.size()};
    m.items.push_back({prefix + std::to_string(itemSeq++), {}});
    return idx;
  }};
  auto addBelt{[&](const std::string& from, const std::string& to) -> std::string {
    const std::string id{"b_" + std::to_string(beltSeq++)};
    m.belts.push_back({id, from, to, rng.range(1, 5), static_cast<std::uint8_t>(rng.range(1, 8))});
    return id;
  }};
  auto randOutPol{[&] { return static_cast<LS::OutputPolicy>(rng.range(0, 3)); }};
  auto randInPol{[&] { return static_cast<LS::InputPolicy>(rng.range(0, 3)); }};
  auto randDist{[&] {
    return static_cast<LS::Dist>(rng.range(0, opt.allowExponential ? 2u : 1u));
  }};

  std::size_t curItemIdx{newItem("it_")};
  std::vector<std::string> curTags;

  // Start with 1 or 2 base sources (2 sources feed a merger or first station).
  std::vector<std::string> liveOutNodes;
  std::vector<std::string> liveOutBelts;
  const std::uint32_t nBaseSrc{rng.coin(1, 3) ? 2u : 1u};
  for (std::uint32_t i{}; i < nBaseSrc; ++i) {
    const std::string sid{"src_" + std::to_string(compSeq++)};
    m.sources.push_back({sid, m.items[curItemIdx].id, ""});
    liveOutNodes.push_back(sid);
  }

  // Helper to attach output belt id onto a producer node by id.
  auto setProducerOut{[&](const std::string& nodeId, const std::string& beltId) {
    for (auto& s : m.sources) if (s.id == nodeId) { s.output = beltId; return; }
    for (auto& s : m.mergers) if (s.id == nodeId) { s.output = beltId; return; }
    for (auto& s : m.stations) if (s.id == nodeId) { s.output = beltId; return; }
  }};

  // Connect current producers (`liveOutNodes`) into `targetNodes` via belts,
  // using a merger and/or splitter as needed.
  auto wireStage{[&](const std::vector<std::string>& producers,
                     const std::vector<std::string>& consumers,
                     std::vector<std::vector<std::string>>& consumerInputs,
                     bool preferMerger) {
    std::vector<std::string> midNodes{producers};
    if (midNodes.size() > 1 && (consumers.size() > 1 || preferMerger)) {
      const std::string mgId{"mg_" + std::to_string(compSeq++)};
      LS::Merger mg{mgId, {}, "", randInPol()};
      for (const auto& p : midNodes) {
        const std::string bid{addBelt(p, mgId)};
        setProducerOut(p, bid);
        mg.inputs.push_back(bid);
      }
      m.mergers.push_back(std::move(mg));
      midNodes = {mgId};
    }
    if (consumers.size() == 1) {
      for (const auto& p : midNodes) {
        const std::string bid{addBelt(p, consumers[0])};
        setProducerOut(p, bid);
        consumerInputs[0].push_back(bid);
      }
    } else {
      // Single producer -> splitter -> consumers.
      const std::string spId{"sp_" + std::to_string(compSeq++)};
      const std::string inBid{addBelt(midNodes[0], spId)};
      setProducerOut(midNodes[0], inBid);
      LS::Splitter sp{spId, inBid, {}, randOutPol()};
      for (std::size_t i{}; i < consumers.size(); ++i) {
        const std::string outBid{addBelt(spId, consumers[i])};
        sp.outputs.push_back(outBid);
        consumerInputs[i].push_back(outBid);
      }
      m.splitters.push_back(std::move(sp));
    }
  }};

  const std::uint32_t nStages{rng.range(opt.minStages, opt.maxStages)};
  for (std::uint32_t st{}; st < nStages; ++st) {
    // Build 1..3 operations for this stage's stations.
    const std::uint32_t nOps{rng.range(1, 3)};
    std::vector<std::string> stageOpIds;
    std::vector<std::string> consumedItems;
    for (std::uint32_t oi{}; oi < nOps; ++oi) {
      const std::uint32_t kind{rng.range(0, 2)}; // 0 transform, 1 tag, 2 attach
      const std::string opId{"op_" + std::to_string(opSeq++)};
      if (kind == 0) {
        const std::size_t nextItemIdx{newItem("it_")};
        LS::TransformOp op{opId, {m.items[curItemIdx].id, curTags}, m.items[nextItemIdx].id, {}};
        if (consumedItems.size() < 3 && rng.coin(1, 3)) {
          const std::size_t ci{newItem("cmp_")};
          op.consumes.push_back({m.items[ci].id, {}});
          consumedItems.push_back(m.items[ci].id);
        }
        m.transforms.push_back(std::move(op));
        curItemIdx = nextItemIdx;
        curTags.clear();
      } else if (kind == 1 || consumedItems.size() >= 3) {
        const std::string tg{"tg_" + std::to_string(tagSeq++)};
        m.items[curItemIdx].tags.push_back(tg);
        m.tags.push_back({opId, {m.items[curItemIdx].id, curTags}, {tg}});
        curTags.push_back(tg);
      } else {
        const std::string tg{"tg_" + std::to_string(tagSeq++)};
        m.items[curItemIdx].tags.push_back(tg);
        const std::size_t ci{newItem("cmp_")};
        m.attaches.push_back(
            {opId, {m.items[curItemIdx].id, curTags}, {{m.items[ci].id, {}}}, {tg}});
        consumedItems.push_back(m.items[ci].id);
        curTags.push_back(tg);
      }
      stageOpIds.push_back(opId);
    }

    const std::uint32_t width{rng.coin(1, 2) ? rng.range(2, 4) : 1u};
    std::vector<std::string> stIds;
    for (std::uint32_t w{}; w < width; ++w)
      stIds.push_back("st_" + std::to_string(compSeq++));
    std::vector<std::vector<std::string>> stInputs(width);

    wireStage(liveOutNodes, stIds, stInputs, rng.coin(1, 2));

    // Supply every consumed component needed by this stage's stations.
    for (const auto& cid : consumedItems) {
      const std::string csrc{"csrc_" + std::to_string(compSeq++)};
      m.sources.push_back({csrc, cid, ""});
      wireStage({csrc}, stIds, stInputs, false);
    }

    for (std::uint32_t w{}; w < width; ++w) {
      LS::Station s;
      s.id = stIds[w];
      s.inputs = std::move(stInputs[w]);
      s.policy = randInPol();
      for (const auto& oid : stageOpIds) {
        const std::uint32_t mean{rng.range(10, 400)};
        const LS::Dist dist{randDist()};
        const std::uint32_t sd{rng.coin(1, 4) ? 0u : rng.range(1, std::max(1u, mean / 2))};
        s.ops.push_back({oid, mean, sd, dist});
      }
      m.stations.push_back(std::move(s));
    }
    liveOutNodes = std::move(stIds);
  }

  // Final sink(s).
  const std::uint32_t nSinks{rng.coin(1, 4) ? 2u : 1u};
  std::vector<std::string> sinkIds;
  for (std::uint32_t i{}; i < nSinks; ++i)
    sinkIds.push_back("sk_" + std::to_string(compSeq++));
  std::vector<std::vector<std::string>> sinkInputs(nSinks);
  wireStage(liveOutNodes, sinkIds, sinkInputs, rng.coin(1, 2));
  for (std::uint32_t i{}; i < nSinks; ++i)
    m.sinks.push_back({sinkIds[i], std::move(sinkInputs[i]), {m.items[curItemIdx].id, curTags}});

  m.run = {.seed = rng.next() & LS::maxSeed,
           .replications = opt.replications,
           .horizon = opt.horizon,
           .warmup = opt.horizon / 20,
           .confidence = std::array<std::uint8_t, 3>{90, 95, 99}[rng.range(0, 2)]};

  if (opt.shuffleArrays) {
    rng.shuffle(m.items);
    rng.shuffle(m.transforms);
    rng.shuffle(m.tags);
    rng.shuffle(m.attaches);
    rng.shuffle(m.sources);
    rng.shuffle(m.splitters);
    rng.shuffle(m.mergers);
    rng.shuffle(m.stations);
    rng.shuffle(m.sinks);
    rng.shuffle(m.belts);
  }
  return m;
}

/// Generate a valid line with approximately `targetNodes` nodes (for L7 §6.8).
inline LS::Model generateSizedLine(std::uint64_t seed, std::uint32_t targetNodes,
                                   std::uint32_t horizon) {
  Prng rng{seed};
  LS::Model b;
  b.version = LS::kSchemaVersion;
  b.items = {{"raw", {}}};
  b.tags = {{"work", {"raw", {}}, {"done"}}};
  b.items[0].tags.push_back("done");
  b.sources = {{"src", "raw", "b_0"}};
  std::uint32_t bid{};
  std::uint32_t nodes{1}; // src
  std::string prev{"src"};
  std::string prevBelt{"b_0"};
  const std::uint32_t interior{targetNodes > 2 ? targetNodes - 2 : 1};
  for (std::uint32_t i{}; i < interior; ++i) {
    if (i + 3 < interior && i % 5 == 1) {
      // Splitter -> 2 parallel stations -> Merger (4 nodes total)
      const std::string sp{"sp_" + std::to_string(i)};
      const std::string sA{"stA_" + std::to_string(i)};
      const std::string sB{"stB_" + std::to_string(i)};
      const std::string mg{"mg_" + std::to_string(i)};
      const std::string bA{"b_" + std::to_string(++bid)};
      const std::string bB{"b_" + std::to_string(++bid)};
      const std::string bC{"b_" + std::to_string(++bid)};
      const std::string bD{"b_" + std::to_string(++bid)};
      const std::string bOut{"b_" + std::to_string(++bid)};
      b.belts.push_back({prevBelt, prev, sp, rng.range(1, 4), 6});
      b.splitters.push_back({sp, prevBelt, {bA, bB}, static_cast<LS::OutputPolicy>(i % 4)});
      b.belts.push_back({bA, sp, sA, rng.range(1, 4), 6});
      b.belts.push_back({bB, sp, sB, rng.range(1, 4), 6});
      b.stations.push_back(
          {sA, {bA}, bC, LS::InputPolicy::FirstBlocked, {{"work", rng.range(40, 120), 10}}});
      b.stations.push_back(
          {sB, {bB}, bD, LS::InputPolicy::FirstBlocked, {{"work", rng.range(40, 120), 10}}});
      b.belts.push_back({bC, sA, mg, rng.range(1, 4), 6});
      b.belts.push_back({bD, sB, mg, rng.range(1, 4), 6});
      b.mergers.push_back({mg, {bC, bD}, bOut, static_cast<LS::InputPolicy>(i % 4)});
      prev = mg;
      prevBelt = bOut;
      nodes += 4;
      i += 3;
    } else {
      const std::string st{"st_" + std::to_string(i)};
      const std::string bOut{"b_" + std::to_string(++bid)};
      b.belts.push_back({prevBelt, prev, st, rng.range(1, 4), 6});
      b.stations.push_back(
          {st, {prevBelt}, bOut, LS::InputPolicy::FirstBlocked, {{"work", rng.range(40, 100), 8}}});
      prev = st;
      prevBelt = bOut;
      ++nodes;
    }
  }
  b.belts.push_back({prevBelt, prev, "out", 2, 6});
  b.sinks = {{"out", {prevBelt}, {"raw", {"done"}}}};
  b.run = {.seed = 42, .replications = 1, .horizon = horizon, .warmup = horizon / 50, .confidence = 95};
  return b;
}

/// Serialise a non-Exponential `LS::Model` to JSON v2 for round-trip checks (§13.5).
inline nlohmann::json modelToJson(const LS::Model& m) {
  using json = nlohmann::json;
  auto reqJ{[](const LS::Requirement& r) {
    json o{{"itemId", r.itemId}};
    if (!r.tags.empty())
      o["tags"] = r.tags;
    return o;
  }};
  auto outPol{[](LS::OutputPolicy p) -> const char* {
    switch (p) {
    case LS::OutputPolicy::ShortestQueue: return "shortestQueue";
    case LS::OutputPolicy::RoundRobin: return "roundRobin";
    case LS::OutputPolicy::Random: return "random";
    case LS::OutputPolicy::FillFirst: return "fillFirst";
    }
    return "shortestQueue";
  }};
  auto inPol{[](LS::InputPolicy p) -> const char* {
    switch (p) {
    case LS::InputPolicy::FirstBlocked: return "firstBlocked";
    case LS::InputPolicy::OldestFirst: return "oldestFirst";
    case LS::InputPolicy::RoundRobin: return "roundRobin";
    case LS::InputPolicy::Priority: return "priority";
    }
    return "firstBlocked";
  }};
  json items = json::array();
  for (const auto& it : m.items) {
    json o{{"id", it.id}};
    if (!it.tags.empty()) o["tags"] = it.tags;
    items.push_back(std::move(o));
  }
  json tr = json::array(), tg = json::array(), at = json::array();
  for (const auto& o : m.transforms) {
    json j{{"id", o.id}, {"needs", reqJ(o.needs)}, {"output", o.output}};
    if (!o.consumes.empty()) {
      json cs = json::array();
      for (const auto& c : o.consumes) cs.push_back(reqJ(c));
      j["consumes"] = std::move(cs);
    }
    tr.push_back(std::move(j));
  }
  for (const auto& o : m.tags)
    tg.push_back({{"id", o.id}, {"needs", reqJ(o.needs)}, {"adds", o.adds}});
  for (const auto& o : m.attaches) {
    json cs = json::array();
    for (const auto& c : o.consumes) cs.push_back(reqJ(c));
    at.push_back({{"id", o.id}, {"needs", reqJ(o.needs)}, {"consumes", std::move(cs)}, {"adds", o.adds}});
  }
  json src = json::array(), sp = json::array(), mg = json::array(),
       st = json::array(), sk = json::array(), bl = json::array();
  for (const auto& s : m.sources)
    src.push_back({{"id", s.id}, {"itemId", s.itemId}, {"output", s.output}});
  for (const auto& s : m.splitters)
    sp.push_back({{"id", s.id}, {"input", s.input}, {"outputs", s.outputs}, {"outputPolicy", outPol(s.policy)}});
  for (const auto& s : m.mergers)
    mg.push_back({{"id", s.id}, {"inputs", s.inputs}, {"output", s.output}, {"inputPolicy", inPol(s.policy)}});
  for (const auto& s : m.stations) {
    json ops = json::array();
    for (const auto& o : s.ops)
      ops.push_back({{"opId", o.opId}, {"mean", o.mean}, {"sd", o.sd},
                     {"dist", o.dist == LS::Dist::Lognormal ? "lognormal" : "normal"}});
    st.push_back({{"id", s.id}, {"inputs", s.inputs}, {"output", s.output},
                  {"inputPolicy", inPol(s.policy)}, {"ops", std::move(ops)}});
  }
  for (const auto& s : m.sinks)
    sk.push_back({{"id", s.id}, {"inputs", s.inputs}, {"needs", reqJ(s.needs)}});
  for (const auto& b : m.belts)
    bl.push_back({{"id", b.id}, {"from", b.from}, {"to", b.to},
                  {"travelTime", b.travelTime}, {"capacity", b.capacity}});
  return {{"version", m.version},
          {"items", std::move(items)},
          {"operations", {{"transform", std::move(tr)}, {"tag", std::move(tg)}, {"attach", std::move(at)}}},
          {"nodes",
           {{"source", std::move(src)},
            {"splitter", std::move(sp)},
            {"merger", std::move(mg)},
            {"station", std::move(st)},
            {"sink", std::move(sk)},
            {"belt", std::move(bl)}}},
          {"run",
           {{"seed", m.run.seed},
            {"replications", m.run.replications},
            {"horizon", m.run.horizon},
            {"warmup", m.run.warmup},
            {"confidence", m.run.confidence}}}};
}

/// Rename every identifier in `m` with a deterministic prefix (for L4 #8).
inline LS::Model renameModelIds(LS::Model m, std::string_view pfx) {
  auto rn{[&](std::string& s) { s = std::string{pfx} + s; }};
  auto rnReq{[&](LS::Requirement& r) {
    rn(r.itemId);
    for (auto& t : r.tags) rn(t);
  }};
  for (auto& it : m.items) {
    rn(it.id);
    for (auto& t : it.tags) rn(t);
  }
  for (auto& o : m.transforms) {
    rn(o.id); rnReq(o.needs); rn(o.output);
    for (auto& c : o.consumes) rnReq(c);
  }
  for (auto& o : m.tags) {
    rn(o.id); rnReq(o.needs);
    for (auto& a : o.adds) rn(a);
  }
  for (auto& o : m.attaches) {
    rn(o.id); rnReq(o.needs);
    for (auto& c : o.consumes) rnReq(c);
    for (auto& a : o.adds) rn(a);
  }
  for (auto& s : m.sources) { rn(s.id); rn(s.itemId); rn(s.output); }
  for (auto& s : m.splitters) { rn(s.id); rn(s.input); for (auto& o : s.outputs) rn(o); }
  for (auto& s : m.mergers) { rn(s.id); rn(s.output); for (auto& i : s.inputs) rn(i); }
  for (auto& s : m.stations) {
    rn(s.id); rn(s.output);
    for (auto& i : s.inputs) rn(i);
    for (auto& o : s.ops) rn(o.opId);
  }
  for (auto& s : m.sinks) { rn(s.id); rnReq(s.needs); for (auto& i : s.inputs) rn(i); }
  for (auto& b : m.belts) { rn(b.id); rn(b.from); rn(b.to); }
  return m;
}

} // namespace lbgen
