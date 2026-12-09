/// @file compileTests.cpp
/// @brief L1 tests of `LS::compile` (Specs §4): the Appendix B facts and one
///        fault injector per compile issue code.
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

namespace {

using json = nlohmann::json;
using LS::IssueCode;

json sample() { return json::parse(lbtest::readFile(lbtest::dataPath("valid/sample_line.json"))); }

LS::Model toModel(const json& doc) {
  auto r{Srv::parseRequest(doc.dump())};
  EXPECT_TRUE(r.has_value()) << (r ? "" : r.error().diagnostics.issues[0].path);
  return r ? *r : LS::Model{};
}

void expectCompileIssue(const json& doc, IssueCode code, std::string_view path) {
  const auto r{LS::compile(toModel(doc))};
  ASSERT_FALSE(r.has_value()) << "expected " << LS::codeName(code);
  const auto& issues{r.error().issues};
  const bool found{std::ranges::any_of(issues, [&](const auto& i) {
    return i.code == code && i.path == path;
  })};
  EXPECT_TRUE(found) << "expected " << LS::codeName(code) << " at " << path
                     << ", first was " << LS::codeName(issues[0].code) << " at "
                     << issues[0].path << ": " << issues[0].message;
}

std::uint16_t engine(const LS::Compilation& c, std::uint8_t kind, std::string_view id) {
  const auto& ids{c.names.ids[kind]};
  return static_cast<std::uint16_t>(std::ranges::find(ids, id) - ids.begin());
}

} // namespace

TEST(compile, SampleLineMatchesAppendixB) {
  const auto r{LS::compile(toModel(sample()))};
  ASSERT_TRUE(r.has_value());
  const auto& c{*r};
  const auto& k{c.compiled};
  // Engine indices.
  EXPECT_EQ(c.names.ids[3], (std::vector<std::string>{"s3", "s1", "s2"}));
  EXPECT_EQ(c.names.ids[5],
            (std::vector<std::string>{"b7", "b4", "b5", "b6", "b2", "b3", "b1"}));
  EXPECT_EQ(c.names.ids[0], (std::vector<std::string>{"src", "bolts"}));
  // Drain order: out, s3, s1, s2, sp1, src, bolts.
  const std::vector<std::uint16_t> drain{
      (4 << 12) | 0, (3 << 12) | 0, (3 << 12) | 1, (3 << 12) | 2, (1 << 12) | 0,
      (0 << 12) | 0, (0 << 12) | 1};
  EXPECT_EQ(k.nodeOfPos, drain);
  EXPECT_EQ(k.levelOfPos, (std::vector<std::uint16_t>{4, 3, 2, 2, 1, 0, 0}));
  // States raw 0, bolt 1, part 2, product 3.
  ASSERT_EQ(k.nStates, 4);
  EXPECT_EQ(k.stateType, (std::vector<std::uint8_t>{1, 3, 2, 4}));
  EXPECT_EQ(k.finalState, (std::vector<std::uint8_t>{0, 0, 0, 1}));
  // s3: input range = belts 1..3, slot candidates 0b011 and 0b100.
  EXPECT_EQ(k.stFirstIn[0], 1);
  EXPECT_EQ(k.stInCount[0], 3);
  EXPECT_EQ(k.stSlotCount[0], 2);
  EXPECT_EQ(k.stSlotCand[0 * 8 + 0], 0b011);
  EXPECT_EQ(k.stSlotCand[0 * 8 + 1], 0b100);
  EXPECT_EQ(k.stAccept[0 * k.nStates + 2], 0b01); // part: slot 0
  EXPECT_EQ(k.stAccept[0 * k.nStates + 1], 0b10); // bolt: slot 1
  EXPECT_EQ(k.stOutState[0 * k.nStates + 2], 3);  // part -> product
  // sp1 sends raw to both outputs.
  EXPECT_EQ(k.spValidOut[0 * k.nStates + 0], 0b11);
  // Drain invariant: consumer before producer on every belt.
  for (std::uint16_t b{}; b < k.nBelts; ++b)
    EXPECT_LT(k.beltConsumerDrain[b], k.beltProducerDrain[b]);
  // The run state fits the stack buffer.
  EXPECT_LE(c.memory.runStateBytes, LS::stackStateMax);
  EXPECT_GT(c.memory.runStateBytes, 93184u);
  // Run config.
  EXPECT_EQ(c.run.windowTicks, 3090528000u);
  EXPECT_EQ(c.run.bucketCount, 256);
  EXPECT_EQ(c.run.confidenceIndex, 1);
  EXPECT_EQ(engine(c, 3, "s3"), 0);
  EXPECT_TRUE(c.warnings.empty());
}

TEST(compile, IsDeterministicOnRepeatedCalls) {
  const auto m{toModel(sample())};
  const auto a{LS::compile(m)};
  const auto b{LS::compile(m)};
  ASSERT_TRUE(a && b);
  EXPECT_EQ(a->compiled.stAccept, b->compiled.stAccept);
  EXPECT_EQ(a->compiled.nodeOfPos, b->compiled.nodeOfPos);
  EXPECT_EQ(a->memory.runStateBytes, b->memory.runStateBytes);
}

TEST(compile, RejectsLimitsOnHandBuiltModels) {
  auto m{toModel(sample())};
  m.belts[0].capacity = 65;
  const auto r{LS::compile(m)};
  ASSERT_FALSE(r);
  EXPECT_EQ(r.error().issues[0].code, IssueCode::OutOfRange);
  EXPECT_EQ(r.error().issues[0].path, "/nodes/belt/0/capacity");
}

TEST(compile, ReportsDuplicateId) {
  auto d{sample()};
  d["nodes"]["belt"][1]["id"] = "s1";
  expectCompileIssue(d, IssueCode::DuplicateId, "/nodes/belt/1/id");
  auto o{sample()};
  o["operations"]["tag"][0]["id"] = "cut";
  expectCompileIssue(o, IssueCode::DuplicateId, "/operations/tag/0/id");
}

TEST(compile, ReportsWiringErrors) {
  auto u{sample()};
  u["nodes"]["belt"][0]["from"] = "nowhere";
  expectCompileIssue(u, IssueCode::UnknownReference, "/nodes/belt/0/from");
  auto w{sample()};
  w["nodes"]["belt"][0]["to"] = "src";
  expectCompileIssue(w, IssueCode::WrongKindReference, "/nodes/belt/0/to");
  auto s{sample()};
  s["nodes"]["belt"][0]["to"] = "src";
  s["nodes"]["belt"][0]["from"] = "sp1";
  s["nodes"]["belt"][0]["to"] = "sp1";
  expectCompileIssue(s, IssueCode::BeltSelfLoop, "/nodes/belt/0");
  auto t{sample()};
  t["nodes"]["station"][1]["inputs"] = json::array({"b2"});
  expectCompileIssue(t, IssueCode::BeltClaimedTwice, "/nodes/station/1/inputs/0");
  auto p{sample()};
  p["nodes"]["belt"][3]["from"] = "s2";
  expectCompileIssue(p, IssueCode::BeltEndpointMismatch, "/nodes/belt/3/from");
  auto n{sample()};
  n["nodes"]["station"][0]["output"] = "b5";
  n["nodes"]["station"][1]["output"] = "b4";
  n["nodes"]["belt"][3]["from"] = "s2";
  n["nodes"]["belt"][4]["from"] = "s1";
  // swapping outputs on both sides is consistent again
  EXPECT_TRUE(LS::compile(toModel(n)).has_value());
  auto np{sample()};
  np["nodes"]["source"][1]["output"] = "b6x";
  np["nodes"]["belt"].push_back(json{{"id", "b6x"}, {"from", "bolts"}, {"to", "s3"},
                                     {"travelTime", 1}, {"capacity", 1}});
  expectCompileIssue(np, IssueCode::BeltNotListedByProducer, "/nodes/belt/5/from");
  expectCompileIssue(np, IssueCode::BeltNotListedByConsumer, "/nodes/belt/7/to");
}

TEST(compile, ReportsSimpleGraphCycle) {
  const json d{
      {"version", 2},
      {"items", {{{"id", "a"}}}},
      {"operations", {{"transform", json::array()}, {"tag", json::array()}, {"attach", json::array()}}},
      {"nodes",
       {{"source", {{{"id", "src"}, {"itemId", "a"}, {"output", "b0"}}}},
        {"splitter", {{{"id", "sp"}, {"input", "b2"}, {"outputs", {"b3", "b4"}}}}},
        {"merger", {{{"id", "mg"}, {"inputs", {"b0", "b3"}}, {"output", "b2"}}}},
        {"station", json::array()},
        {"sink", {{{"id", "out"}, {"inputs", {"b4"}}, {"needs", {{"itemId", "a"}}}}}},
        {"belt",
         {{{"id", "b0"}, {"from", "src"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b2"}, {"from", "mg"}, {"to", "sp"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b3"}, {"from", "sp"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b4"}, {"from", "sp"}, {"to", "out"}, {"travelTime", 1}, {"capacity", 1}}}}}},
      {"run", {{"seed", 1}, {"replications", 1}, {"horizon", 100}, {"warmup", 0}, {"confidence", 95}}}};
  expectCompileIssue(d, IssueCode::GraphCycle, "/nodes/splitter/0");
}

TEST(compile, ReportsItemTagAndOperationErrors) {
  auto i{sample()};
  i["nodes"]["source"][0]["itemId"] = "nothing";
  expectCompileIssue(i, IssueCode::UnknownItem, "/nodes/source/0/itemId");
  auto t{sample()};
  t["operations"]["tag"][0]["adds"] = json::array({"shiny"});
  expectCompileIssue(t, IssueCode::UnknownTag, "/operations/tag/0/adds/0");
  auto o{sample()};
  o["nodes"]["station"][0]["ops"][0]["opId"] = "weld";
  expectCompileIssue(o, IssueCode::UnknownOperation, "/nodes/station/0/ops/0/opId");
  auto s{sample()};
  s["operations"]["transform"][0]["output"] = "raw";
  expectCompileIssue(s, IssueCode::TransformSameType, "/operations/transform/0/output");
  auto k{sample()};
  k["nodes"]["source"].push_back(json{{"id", "src2"}, {"itemId", "part"}, {"output", "b9"}});
  k["nodes"]["sink"].push_back(json{{"id", "out2"}, {"inputs", {"b9"}}, {"needs", {{"itemId", "part"}}}});
  k["nodes"]["belt"].push_back(json{{"id", "b9"}, {"from", "src2"}, {"to", "out2"},
                                    {"travelTime", 1}, {"capacity", 1}});
  expectCompileIssue(k, IssueCode::SinkMismatch, "/nodes/sink/1/needs");
}

TEST(compile, ReportsRecipeErrors) {
  auto m{sample()};
  m["nodes"]["station"][2]["ops"][1]["opId"] = "cut";
  expectCompileIssue(m, IssueCode::RecipeTypeMismatch, "/nodes/station/2/ops/1");
  auto u{sample()};
  // paint transforms to product; drill needs a part afterwards.
  u["operations"]["tag"].push_back(json{{"id", "gloss"}, {"needs", {{"itemId", "product"}, {"tags", {"shiny"}}}}, {"adds", {"shiny"}}});
  u["items"][3]["tags"] = json::array({"shiny"});
  u["nodes"]["station"][2]["ops"].push_back(json{{"opId", "gloss"}, {"mean", 1}, {"sd", 0}});
  expectCompileIssue(u, IssueCode::RecipeUnsatisfiable, "/nodes/station/2/ops/3");
  auto s{sample()};
  json att{{"id", "many"}, {"needs", {{"itemId", "part"}}},
           {"consumes", json::array()}, {"adds", {"bolted"}}};
  for (int i{}; i < 7; ++i)
    att["consumes"].push_back(json{{"itemId", "bolt"}});
  s["operations"]["attach"].push_back(att);
  s["nodes"]["station"][2]["ops"].push_back(json{{"opId", "many"}, {"mean", 1}, {"sd", 0}});
  s["nodes"]["station"][2]["ops"][2]["opId"] = "drill";
  expectCompileIssue(s, IssueCode::TooManySlots, "/nodes/station/2/ops");
}

TEST(compile, ReportsRoutingErrors) {
  auto u{sample()};
  // bolts arrive at s1, which cannot use them.
  u["nodes"]["station"][0]["inputs"] = json::array({"b2", "b6"});
  u["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
  u["nodes"]["belt"][5]["to"] = "s1";
  expectCompileIssue(u, IssueCode::UnroutableState, "/nodes/belt/5");
  auto sl{sample()};
  // s3 loses its bolt input: slot 1 cannot be supplied.
  sl["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
  sl["nodes"]["sink"][0]["inputs"] = json::array({"b7", "b6"});
  sl["nodes"]["belt"][5]["to"] = "out";
  const auto r{LS::compile(toModel(sl))};
  ASSERT_FALSE(r);
  EXPECT_TRUE(std::ranges::any_of(r.error().issues, [](const auto& i) {
    return i.code == IssueCode::SlotUnsatisfiable && i.path == "/nodes/station/2/inputs";
  }));
  auto sk{sample()};
  sk["nodes"]["sink"][0]["needs"]["tags"] = json::array();
  sk["items"][3]["tags"] = json::array({"gold"});
  sk["nodes"]["sink"][0]["needs"]["tags"] = json::array({"gold"});
  // Nothing upstream is useful any more; the first belt reports it.
  expectCompileIssue(sk, IssueCode::UnroutableState, "/nodes/belt/0");

  // Only a consumed component enters an attach station: all arriving states are
  // useful (no unroutable_state), yet no final product can reach the sink.
  const json su{
      {"version", 2},
      {"items", {{{"id", "part"}, {"tags", {"bolted"}}}, {{"id", "bolt"}}, {{"id", "product"}}}},
      {"operations",
       {{"transform",
         {{{"id", "finish"},
           {"needs", {{"itemId", "part"}, {"tags", {"bolted"}}}},
           {"output", "product"}}}},
        {"tag", json::array()},
        {"attach",
         {{{"id", "bolt_op"},
           {"needs", {{"itemId", "part"}}},
           {"consumes", {{{"itemId", "bolt"}}}},
           {"adds", {"bolted"}}}}}}},
      {"nodes",
       {{"source", {{{"id", "bolts"}, {"itemId", "bolt"}, {"output", "b1"}}}},
        {"splitter", json::array()},
        {"merger", json::array()},
        {"station",
         {{{"id", "s1"},
           {"inputs", {"b1"}},
           {"output", "b2"},
           {"ops",
            {{{"opId", "bolt_op"}, {"mean", 10}, {"sd", 0}},
             {{"opId", "finish"}, {"mean", 10}, {"sd", 0}}}}}}},
        {"sink", {{{"id", "out"}, {"inputs", {"b2"}}, {"needs", {{"itemId", "product"}}}}}},
        {"belt",
         {{{"id", "b1"}, {"from", "bolts"}, {"to", "s1"}, {"travelTime", 1}, {"capacity", 2}},
          {{"id", "b2"}, {"from", "s1"}, {"to", "out"}, {"travelTime", 1}, {"capacity", 2}}}}}},
      {"run", {{"seed", 1}, {"replications", 1}, {"horizon", 100}, {"warmup", 0}, {"confidence", 95}}}};
  expectCompileIssue(su, IssueCode::SinkUnreachable, "/nodes/sink");
}

TEST(compile, ReportsWarmupTooLong) {
  auto d{sample()};
  d["run"]["horizon"] = 1000;
  d["run"]["warmup"] = 501;
  expectCompileIssue(d, IssueCode::WarmupTooLong, "/run/warmup");
  d["run"]["warmup"] = 500;
  EXPECT_TRUE(LS::compile(toModel(d)).has_value());
}

TEST(compile, EmitsWarnings) {
  auto d{sample()};
  d["nodes"]["station"][0]["ops"][0]["mean"] = 100;
  d["nodes"]["station"][0]["ops"][0]["sd"] = 100;
  const auto r{LS::compile(toModel(d))};
  ASSERT_TRUE(r);
  ASSERT_EQ(r->warnings.size(), 2u);
  EXPECT_EQ(r->warnings[0].code, LS::WarningCode::MeanShift);
  EXPECT_EQ(r->warnings[0].path, "/nodes/station/0/ops/0");
  EXPECT_EQ(r->warnings[1].code, LS::WarningCode::HighCvNormal);
}

TEST(compile, ReportsTooManyStates) {
  // 13 sequential optional-tag stages produce 2^13 = 8192 > 4096 distinct states.
  LS::Model m;
  LS::ItemDecl it{"p", {}};
  for (int i{}; i < 13; ++i) {
    const std::string t{"t" + std::to_string(i)};
    it.tags.push_back(t);
    m.tags.push_back({"op" + std::to_string(i), {"p", {}}, {t}});
  }
  m.items.push_back(std::move(it));
  m.sources.push_back({"src", "p", "b_in"});
  std::string prevNode{"src"}, prevBelt{"b_in"};
  for (int i{}; i < 13; ++i) {
    const std::string sp{"sp" + std::to_string(i)};
    const std::string st{"st" + std::to_string(i)};
    const std::string mg{"mg" + std::to_string(i)};
    const std::string bTag{"bt" + std::to_string(i)};
    const std::string bPass{"bp" + std::to_string(i)};
    const std::string bDone{"bd" + std::to_string(i)};
    const std::string bOut{"bo" + std::to_string(i)};
    m.belts.push_back({prevBelt, prevNode, sp, 1, 2});
    m.splitters.push_back({sp, prevBelt, {bTag, bPass}, LS::OutputPolicy::RoundRobin});
    m.belts.push_back({bTag, sp, st, 1, 2});
    m.belts.push_back({bPass, sp, mg, 1, 2});
    m.stations.push_back(
        {st, {bTag}, bDone, LS::InputPolicy::FirstBlocked, {{"op" + std::to_string(i), 10, 0}}});
    m.belts.push_back({bDone, st, mg, 1, 2});
    m.mergers.push_back({mg, {bDone, bPass}, bOut, LS::InputPolicy::FirstBlocked});
    prevNode = mg;
    prevBelt = bOut;
  }
  m.belts.push_back({prevBelt, prevNode, "out", 1, 2});
  m.sinks.push_back({"out", {prevBelt}, {"p", {}}});
  m.run = {.seed = 1, .replications = 1, .horizon = 100, .warmup = 0, .confidence = 95};
  const auto r{LS::compile(m)};
  ASSERT_FALSE(r.has_value());
  EXPECT_EQ(r.error().issues[0].code, IssueCode::TooManyStates);
  EXPECT_EQ(r.error().issues[0].path, "/nodes");
}

TEST(compile, RecipeTypeMismatchDoesNotCascadeToUnsatisfiable) {
  auto d{sample()};
  // After paint (transform -> product), append drill (works on part, needs no tags)
  // and bolt (works on part, needs tag 'drilled'). Neither should emit RecipeUnsatisfiable.
  d["nodes"]["station"][2]["ops"].push_back(json{{"opId", "bolt"}, {"mean", 10}, {"sd", 0}});
  const auto r{LS::compile(toModel(d))};
  ASSERT_FALSE(r.has_value());
  ASSERT_EQ(r.error().issues.size(), 1u);
  EXPECT_EQ(r.error().issues[0].code, IssueCode::RecipeTypeMismatch);
  EXPECT_EQ(r.error().issues[0].path, "/nodes/station/2/ops/3");
}

TEST(compile, MetaTestEveryIssueAndWarningCodeHasFaultInjector) {
  // Specs §13.5: enumerate every public IssueCode and WarningCode via allIssueCodes() /
  // allWarningCodes() and verify a fault injector triggers each code at its expected path.
  struct Fault {
    IssueCode code;
    std::string path;
    std::function<std::vector<LS::Issue>()> run;
  };
  auto parseIssues{[](const std::string& text) {
    const auto r{Srv::parseRequest(text)};
    EXPECT_FALSE(r.has_value());
    return r ? std::vector<LS::Issue>{} : r.error().diagnostics.issues;
  }};
  auto compileJsonIssues{[&](const json& d) {
    const auto r{LS::compile(toModel(d))};
    EXPECT_FALSE(r.has_value());
    return r ? std::vector<LS::Issue>{} : r.error().issues;
  }};

  std::vector<Fault> injectors{
      {IssueCode::MalformedJson, "", [&] { return parseIssues("{bad"); }},
      {IssueCode::UnsupportedVersion, "/version", [&] {
         auto d{sample()}; d["version"] = 1; return parseIssues(d.dump());
       }},
      {IssueCode::UnknownKey, "/analysis", [&] {
         auto d{sample()}; d["analysis"] = json::object(); return parseIssues(d.dump());
       }},
      {IssueCode::MissingKey, "/run/seed", [&] {
         auto d{sample()}; d["run"].erase("seed"); return parseIssues(d.dump());
       }},
      {IssueCode::WrongType, "/nodes/belt/0/capacity", [&] {
         auto d{sample()}; d["nodes"]["belt"][0]["capacity"] = 2.5; return parseIssues(d.dump());
       }},
      {IssueCode::OutOfRange, "/nodes/belt/0/capacity", [&] {
         auto d{sample()}; d["nodes"]["belt"][0]["capacity"] = 65; return parseIssues(d.dump());
       }},
      {IssueCode::BadId, "/items/0/id", [&] {
         auto d{sample()}; d["items"][0]["id"] = "9bad"; return parseIssues(d.dump());
       }},
      {IssueCode::BadEnum, "/run/confidence", [&] {
         auto d{sample()}; d["run"]["confidence"] = 85; return parseIssues(d.dump());
       }},
      {IssueCode::TooFew, "/nodes/source", [&] {
         auto d{sample()}; d["nodes"]["source"] = json::array(); return parseIssues(d.dump());
       }},
      {IssueCode::TooMany, "/nodes/station", [&] {
         auto d{sample()};
         for (int i{}; i < 512; ++i) d["nodes"]["station"].push_back(d["nodes"]["station"][0]);
         return parseIssues(d.dump());
       }},
      {IssueCode::DuplicateEntry, "/items/1/tags/1", [&] {
         auto d{sample()}; d["items"][1]["tags"] = json::array({"drilled", "drilled"});
         return parseIssues(d.dump());
       }},
      {IssueCode::DuplicateId, "/nodes/belt/1/id", [&] {
         auto d{sample()}; d["nodes"]["belt"][1]["id"] = "s1"; return compileJsonIssues(d);
       }},
      {IssueCode::UnknownReference, "/nodes/belt/0/from", [&] {
         auto d{sample()}; d["nodes"]["belt"][0]["from"] = "nope"; return compileJsonIssues(d);
       }},
      {IssueCode::WrongKindReference, "/nodes/belt/0/to", [&] {
         auto d{sample()}; d["nodes"]["belt"][0]["to"] = "src"; return compileJsonIssues(d);
       }},
      {IssueCode::BeltSelfLoop, "/nodes/belt/0", [&] {
         auto d{sample()}; d["nodes"]["belt"][0]["from"] = "sp1"; d["nodes"]["belt"][0]["to"] = "sp1";
         return compileJsonIssues(d);
       }},
      {IssueCode::BeltClaimedTwice, "/nodes/station/1/inputs/0", [&] {
         auto d{sample()}; d["nodes"]["station"][1]["inputs"] = json::array({"b2"});
         return compileJsonIssues(d);
       }},
      {IssueCode::BeltNotListedByProducer, "/nodes/belt/5/from", [&] {
         auto d{sample()};
         d["nodes"]["source"][1]["output"] = "b6x";
         d["nodes"]["belt"].push_back({{"id", "b6x"}, {"from", "bolts"}, {"to", "s3"},
                                       {"travelTime", 1}, {"capacity", 1}});
         return compileJsonIssues(d);
       }},
      {IssueCode::BeltNotListedByConsumer, "/nodes/belt/7/to", [&] {
         auto d{sample()};
         d["nodes"]["source"][1]["output"] = "b6x";
         d["nodes"]["belt"].push_back({{"id", "b6x"}, {"from", "bolts"}, {"to", "s3"},
                                       {"travelTime", 1}, {"capacity", 1}});
         return compileJsonIssues(d);
       }},
      {IssueCode::BeltEndpointMismatch, "/nodes/belt/3/from", [&] {
         auto d{sample()}; d["nodes"]["belt"][3]["from"] = "s2"; return compileJsonIssues(d);
       }},
      {IssueCode::GraphCycle, "/nodes/splitter/0", [&] {
         const json d{
             {"version", 2},
             {"items", {{{"id", "a"}}}},
             {"operations", {{"transform", json::array()}, {"tag", json::array()}, {"attach", json::array()}}},
             {"nodes",
              {{"source", {{{"id", "src"}, {"itemId", "a"}, {"output", "b0"}}}},
               {"splitter", {{{"id", "sp"}, {"input", "b2"}, {"outputs", {"b3", "b4"}}}}},
               {"merger", {{{"id", "mg"}, {"inputs", {"b0", "b3"}}, {"output", "b2"}}}},
               {"station", json::array()},
               {"sink", {{{"id", "out"}, {"inputs", {"b4"}}, {"needs", {{"itemId", "a"}}}}}},
               {"belt",
                {{{"id", "b0"}, {"from", "src"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
                 {{"id", "b2"}, {"from", "mg"}, {"to", "sp"}, {"travelTime", 1}, {"capacity", 1}},
                 {{"id", "b3"}, {"from", "sp"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
                 {{"id", "b4"}, {"from", "sp"}, {"to", "out"}, {"travelTime", 1}, {"capacity", 1}}}}}},
             {"run", {{"seed", 1}, {"replications", 1}, {"horizon", 100}, {"warmup", 0}, {"confidence", 95}}}};
         return compileJsonIssues(d);
       }},
      {IssueCode::UnknownItem, "/nodes/source/0/itemId", [&] {
         auto d{sample()}; d["nodes"]["source"][0]["itemId"] = "ghost"; return compileJsonIssues(d);
       }},
      {IssueCode::UnknownTag, "/operations/tag/0/adds/0", [&] {
         auto d{sample()}; d["operations"]["tag"][0]["adds"] = json::array({"shiny"});
         return compileJsonIssues(d);
       }},
      {IssueCode::UnknownOperation, "/nodes/station/0/ops/0/opId", [&] {
         auto d{sample()}; d["nodes"]["station"][0]["ops"][0]["opId"] = "weld";
         return compileJsonIssues(d);
       }},
      {IssueCode::TransformSameType, "/operations/transform/0/output", [&] {
         auto d{sample()}; d["operations"]["transform"][0]["output"] = "raw";
         return compileJsonIssues(d);
       }},
      {IssueCode::SinkMismatch, "/nodes/sink/1/needs", [&] {
         auto d{sample()};
         d["nodes"]["source"].push_back({{"id", "src2"}, {"itemId", "part"}, {"output", "b9"}});
         d["nodes"]["sink"].push_back({{"id", "out2"}, {"inputs", {"b9"}}, {"needs", {{"itemId", "part"}}}});
         d["nodes"]["belt"].push_back({{"id", "b9"}, {"from", "src2"}, {"to", "out2"},
                                       {"travelTime", 1}, {"capacity", 1}});
         return compileJsonIssues(d);
       }},
      {IssueCode::RecipeTypeMismatch, "/nodes/station/2/ops/1", [&] {
         auto d{sample()}; d["nodes"]["station"][2]["ops"][1]["opId"] = "cut";
         return compileJsonIssues(d);
       }},
      {IssueCode::RecipeUnsatisfiable, "/nodes/station/2/ops/3", [&] {
         auto d{sample()};
         d["items"][3]["tags"] = json::array({"shiny"});
         d["operations"]["tag"].push_back(
             {{"id", "gloss"}, {"needs", {{"itemId", "product"}, {"tags", {"shiny"}}}}, {"adds", {"shiny"}}});
         d["nodes"]["station"][2]["ops"].push_back({{"opId", "gloss"}, {"mean", 1}, {"sd", 0}});
         return compileJsonIssues(d);
       }},
      {IssueCode::TooManySlots, "/nodes/station/2/ops", [&] {
         auto d{sample()};
         json att{{"id", "many"}, {"needs", {{"itemId", "part"}}}, {"consumes", json::array()}, {"adds", {"bolted"}}};
         for (int i{}; i < 7; ++i) att["consumes"].push_back({{"itemId", "bolt"}});
         d["operations"]["attach"].push_back(att);
         d["nodes"]["station"][2]["ops"][2]["opId"] = "drill";
         d["nodes"]["station"][2]["ops"].push_back({{"opId", "many"}, {"mean", 1}, {"sd", 0}});
         return compileJsonIssues(d);
       }},
      {IssueCode::TooManyStates, "/nodes", [] {
         LS::Model m;
         LS::ItemDecl it{"p", {}};
         for (int i{}; i < 13; ++i) {
           const std::string t{"t" + std::to_string(i)};
           it.tags.push_back(t);
           m.tags.push_back({"op" + std::to_string(i), {"p", {}}, {t}});
         }
         m.items.push_back(std::move(it));
         m.sources.push_back({"src", "p", "b_in"});
         std::string prevNode{"src"}, prevBelt{"b_in"};
         for (int i{}; i < 13; ++i) {
           const std::string sp{"sp" + std::to_string(i)}, st{"st" + std::to_string(i)},
               mg{"mg" + std::to_string(i)}, bT{"bt" + std::to_string(i)},
               bP{"bp" + std::to_string(i)}, bD{"bd" + std::to_string(i)}, bO{"bo" + std::to_string(i)};
           m.belts.push_back({prevBelt, prevNode, sp, 1, 2});
           m.splitters.push_back({sp, prevBelt, {bT, bP}, LS::OutputPolicy::RoundRobin});
           m.belts.push_back({bT, sp, st, 1, 2});
           m.belts.push_back({bP, sp, mg, 1, 2});
           m.stations.push_back({st, {bT}, bD, LS::InputPolicy::FirstBlocked, {{"op" + std::to_string(i), 10, 0}}});
           m.belts.push_back({bD, st, mg, 1, 2});
           m.mergers.push_back({mg, {bD, bP}, bO, LS::InputPolicy::FirstBlocked});
           prevNode = mg; prevBelt = bO;
         }
         m.belts.push_back({prevBelt, prevNode, "out", 1, 2});
         m.sinks.push_back({"out", {prevBelt}, {"p", {}}});
         m.run = {.seed = 1, .replications = 1, .horizon = 100, .warmup = 0, .confidence = 95};
         const auto r{LS::compile(m)};
         return r ? std::vector<LS::Issue>{} : r.error().issues;
       }},
      {IssueCode::UnroutableState, "/nodes/belt/5", [&] {
         auto d{sample()};
         d["nodes"]["station"][0]["inputs"] = json::array({"b2", "b6"});
         d["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
         d["nodes"]["belt"][5]["to"] = "s1";
         return compileJsonIssues(d);
       }},
      {IssueCode::SlotUnsatisfiable, "/nodes/station/2/inputs", [&] {
         auto d{sample()};
         d["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
         d["nodes"]["sink"][0]["inputs"] = json::array({"b7", "b6"});
         d["nodes"]["belt"][5]["to"] = "out";
         return compileJsonIssues(d);
       }},
      {IssueCode::SinkUnreachable, "/nodes/sink", [&] {
         const json su{
             {"version", 2},
             {"items", {{{"id", "part"}, {"tags", {"bolted"}}}, {{"id", "bolt"}}, {{"id", "product"}}}},
             {"operations",
              {{"transform", {{{"id", "finish"}, {"needs", {{"itemId", "part"}, {"tags", {"bolted"}}}}, {"output", "product"}}}},
               {"tag", json::array()},
               {"attach", {{{"id", "bolt_op"}, {"needs", {{"itemId", "part"}}}, {"consumes", {{{"itemId", "bolt"}}}}, {"adds", {"bolted"}}}}}}},
             {"nodes",
              {{"source", {{{"id", "bolts"}, {"itemId", "bolt"}, {"output", "b1"}}}},
               {"splitter", json::array()},
               {"merger", json::array()},
               {"station", {{{"id", "s1"}, {"inputs", {"b1"}}, {"output", "b2"}, {"ops", {{{"opId", "bolt_op"}, {"mean", 10}, {"sd", 0}}, {{"opId", "finish"}, {"mean", 10}, {"sd", 0}}}}}}},
               {"sink", {{{"id", "out"}, {"inputs", {"b2"}}, {"needs", {{"itemId", "product"}}}}}},
               {"belt", {{{"id", "b1"}, {"from", "bolts"}, {"to", "s1"}, {"travelTime", 1}, {"capacity", 2}},
                         {{"id", "b2"}, {"from", "s1"}, {"to", "out"}, {"travelTime", 1}, {"capacity", 2}}}}}},
             {"run", {{"seed", 1}, {"replications", 1}, {"horizon", 100}, {"warmup", 0}, {"confidence", 95}}}};
         return compileJsonIssues(su);
       }},
      {IssueCode::WarmupTooLong, "/run/warmup", [&] {
         auto d{sample()}; d["run"]["horizon"] = 1000; d["run"]["warmup"] = 501;
         return compileJsonIssues(d);
       }},
  };

  std::set<IssueCode> covered;
  for (const auto& f : injectors) {
    covered.insert(f.code);
    const auto issues{f.run()};
    const bool hit{std::ranges::any_of(issues, [&](const LS::Issue& i) {
      return i.code == f.code && i.path == f.path;
    })};
    EXPECT_TRUE(hit) << "injector failed for " << LS::codeName(f.code) << " at " << f.path;
  }
  for (const auto code : LS::allIssueCodes())
    EXPECT_TRUE(covered.contains(code)) << "missing fault injector for " << LS::codeName(code);

  // Warning codes meta-check.
  auto dw{sample()};
  dw["nodes"]["station"][0]["ops"][0]["mean"] = 100;
  dw["nodes"]["station"][0]["ops"][0]["sd"] = 100;
  const auto rw{LS::compile(toModel(dw))};
  ASSERT_TRUE(rw.has_value());
  std::set<LS::WarningCode> coveredW;
  for (const auto& wn : rw->warnings)
    coveredW.insert(wn.code);
  for (const auto code : LS::allWarningCodes())
    EXPECT_TRUE(coveredW.contains(code)) << "missing warning trigger for " << LS::codeName(code);
}
