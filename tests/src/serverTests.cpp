/// @file serverTests.cpp
/// @brief L1 tests of `srv.parser` and `srv.diagnostics` (Specs §3, §13.2).
#include <gmock/gmock.h>

import srv.parser;
import srv.diagnostics;
import LineSimulator;
import nlohmann.json;
import std;

namespace {

using json = nlohmann::json;
using LS::IssueCode;

std::string readFile(const std::string& path) {
  std::ifstream in{path, std::ios::binary};
  return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

json sample() {
  return json::parse(
      readFile(std::string{LB_TEST_DATA_DIR} + "/valid/sample_line.json"));
}

/// Parse a document and return its single expected failure.
Srv::ParseFailure failure(const json& doc) {
  auto r{Srv::parseRequest(doc.dump())};
  EXPECT_FALSE(r.has_value());
  return r ? Srv::ParseFailure{} : r.error();
}

void expectIssue(const json& doc, IssueCode code, std::string_view path) {
  const auto f{failure(doc)};
  ASSERT_FALSE(f.diagnostics.issues.empty());
  EXPECT_EQ(f.kind, Srv::JSONError::Invalid);
  const bool found{std::ranges::any_of(f.diagnostics.issues, [&](const auto& i) {
    return i.code == code && i.path == path;
  })};
  EXPECT_TRUE(found) << "expected " << LS::codeName(code) << " at " << path
                     << ", first was " << LS::codeName(f.diagnostics.issues[0].code)
                     << " at " << f.diagnostics.issues[0].path;
}

} // namespace

TEST(parseRequest, ParsesSampleLineWithDefaults) {
  auto r{Srv::parseRequest(sample().dump())};
  ASSERT_TRUE(r.has_value());
  const LS::Model& m{*r};
  EXPECT_EQ(m.items.size(), 4u);
  EXPECT_EQ(m.stations.size(), 3u);
  EXPECT_EQ(m.belts.size(), 7u);
  EXPECT_EQ(m.items[0].tags.size(), 0u);                       // default
  EXPECT_EQ(m.transforms[0].consumes.size(), 0u);              // default
  EXPECT_EQ(m.stations[0].policy, LS::InputPolicy::FirstBlocked); // default
  EXPECT_EQ(m.stations[2].policy, LS::InputPolicy::OldestFirst);
  EXPECT_EQ(m.stations[2].ops[1].dist, LS::Dist::Normal);      // default
  EXPECT_EQ(m.run.horizon, 3153600000u);
  EXPECT_EQ(m.run.confidence, 95);
}

TEST(parseRequest, IsDeterministicOnRepeatedCalls) {
  const auto text{sample().dump()};
  const auto a{Srv::parseRequest(text)};
  const auto b{Srv::parseRequest(text)};
  ASSERT_TRUE(a && b);
  EXPECT_EQ(a->stations[2].ops[2].mean, b->stations[2].ops[2].mean);
  EXPECT_EQ(a->belts[6].id, b->belts[6].id);
}

TEST(parseRequest, ReportsMalformedJsonWithPosition) {
  const auto r{Srv::parseRequest("{\n  \"version\": 2,\n  oops }")};
  ASSERT_FALSE(r);
  EXPECT_EQ(r.error().kind, Srv::JSONError::Malformed);
  ASSERT_EQ(r.error().diagnostics.issues.size(), 1u);
  const auto& i{r.error().diagnostics.issues[0]};
  EXPECT_EQ(i.code, IssueCode::MalformedJson);
  ASSERT_TRUE(i.pos.has_value());
  EXPECT_EQ(i.pos->line, 3u);
}

TEST(parseRequest, ReportsNumberOverflowAsMalformed) {
  const auto r{Srv::parseRequest(R"({"version": 1e999})")};
  ASSERT_FALSE(r);
  EXPECT_EQ(r.error().kind, Srv::JSONError::Malformed);
  EXPECT_EQ(r.error().diagnostics.issues[0].code, IssueCode::MalformedJson);
}

TEST(parseRequest, StopsAfterUnsupportedVersion) {
  auto d{sample()};
  d["version"] = 1;
  d["bogus"] = true;
  const auto f{failure(d)};
  ASSERT_EQ(f.diagnostics.issues.size(), 1u);
  EXPECT_EQ(f.diagnostics.issues[0].code, IssueCode::UnsupportedVersion);
  EXPECT_EQ(f.diagnostics.issues[0].path, "/version");
}

TEST(parseRequest, RejectsDroppedKeys) {
  auto d{sample()};
  d["analysis"] = json{{"probes", true}};
  expectIssue(d, IssueCode::UnknownKey, "/analysis");

  auto e{sample()};
  e["nodes"]["station"][0]["candidates"] = json::array();
  expectIssue(e, IssueCode::UnknownKey, "/nodes/station/0/candidates");

  auto w{sample()};
  w["run"]["warmupPct"] = 2;
  expectIssue(w, IssueCode::UnknownKey, "/run/warmupPct");
}

TEST(parseRequest, ReportsMissingKey) {
  auto d{sample()};
  d["run"].erase("seed");
  expectIssue(d, IssueCode::MissingKey, "/run/seed");
}

TEST(parseRequest, ReportsWrongType) {
  auto d{sample()};
  d["nodes"]["belt"][0]["capacity"] = 2.5;
  expectIssue(d, IssueCode::WrongType, "/nodes/belt/0/capacity");
  auto e{sample()};
  e["nodes"] = json::array();
  expectIssue(e, IssueCode::WrongType, "/nodes");
}

TEST(parseRequest, ChecksLimitsAtTheBoundAndOnePast) {
  auto ok{sample()};
  ok["nodes"]["belt"][0]["capacity"] = LS::maxBeltCapacity;
  ok["nodes"]["belt"][1]["travelTime"] = LS::maxDuration;
  ok["run"]["seed"] = LS::maxSeed;
  ok["run"]["replications"] = LS::maxReplications;
  EXPECT_TRUE(Srv::parseRequest(ok.dump()).has_value());

  auto cap{sample()};
  cap["nodes"]["belt"][0]["capacity"] = LS::maxBeltCapacity + 1;
  expectIssue(cap, IssueCode::OutOfRange, "/nodes/belt/0/capacity");
  auto zero{sample()};
  zero["nodes"]["belt"][0]["capacity"] = 0;
  expectIssue(zero, IssueCode::OutOfRange, "/nodes/belt/0/capacity");
  auto neg{sample()};
  neg["nodes"]["station"][0]["ops"][0]["sd"] = -1;
  expectIssue(neg, IssueCode::OutOfRange, "/nodes/station/0/ops/0/sd");
  auto seed{sample()};
  seed["run"]["seed"] = LS::maxSeed + 1;
  expectIssue(seed, IssueCode::OutOfRange, "/run/seed");
  auto reps{sample()};
  reps["run"]["replications"] = LS::maxReplications + 1;
  expectIssue(reps, IssueCode::OutOfRange, "/run/replications");
  auto hor{sample()};
  hor["run"]["horizon"] = std::uint64_t{LS::maxHorizon} + 1;
  expectIssue(hor, IssueCode::OutOfRange, "/run/horizon");
}

TEST(parseRequest, ReportsBadIdAndBadEnum) {
  auto d{sample()};
  d["items"][0]["id"] = "9raw";
  expectIssue(d, IssueCode::BadId, "/items/0/id");
  auto e{sample()};
  e["nodes"]["splitter"][0]["outputPolicy"] = "fastest";
  expectIssue(e, IssueCode::BadEnum, "/nodes/splitter/0/outputPolicy");
  auto c{sample()};
  c["run"]["confidence"] = 80;
  expectIssue(c, IssueCode::BadEnum, "/run/confidence");
  auto longId{sample()};
  longId["items"][0]["id"] = std::string(LS::maxIdLength + 1, 'a');
  expectIssue(longId, IssueCode::BadId, "/items/0/id");
}

TEST(parseRequest, ReportsTooFewTooManyAndDuplicates) {
  auto d{sample()};
  d["nodes"]["source"] = json::array();
  expectIssue(d, IssueCode::TooFew, "/nodes/source");
  auto s{sample()};
  s["nodes"]["splitter"][0]["outputs"] = json::array({"b2"});
  expectIssue(s, IssueCode::TooFew, "/nodes/splitter/0/outputs");
  auto t{sample()};
  t["items"][1]["tags"] = json::array({"drilled", "drilled"});
  expectIssue(t, IssueCode::DuplicateEntry, "/items/1/tags/1");
  auto empty{sample()};
  empty["items"][1]["tags"] = json::array();
  EXPECT_TRUE(Srv::parseRequest(empty.dump()).has_value()); // 0 tags allowed
}

TEST(parseRequest, TruncatesAt64Issues) {
  auto d{sample()};
  for (int i{}; i < 80; ++i)
    d["extra" + std::to_string(100 + i)] = i;
  const auto f{failure(d)};
  EXPECT_EQ(f.diagnostics.issues.size(), LS::maxIssues);
  EXPECT_TRUE(f.diagnostics.truncated);
  const auto body{json::parse(Srv::errorBody(f))};
  EXPECT_EQ(body["error"], "invalid_document");
  EXPECT_EQ(body["truncated"], true);
  EXPECT_EQ(body["issues"][0]["code"], "unknown_key");
}

TEST(parseRequest, OrdersUnknownKeysAlphabetically) {
  auto d{sample()};
  d["zeta"] = 1;
  d["alpha"] = 1;
  const auto f{failure(d)};
  ASSERT_GE(f.diagnostics.issues.size(), 2u);
  EXPECT_EQ(f.diagnostics.issues[0].path, "/alpha");
  EXPECT_EQ(f.diagnostics.issues[1].path, "/zeta");
}

TEST(httpStatus, MapsKinds) {
  EXPECT_EQ(Srv::httpStatus(Srv::JSONError::Malformed), 400);
  EXPECT_EQ(Srv::httpStatus(Srv::JSONError::Invalid), 422);
}

TEST(simpleErrorBody, OmitsEmptyMessage) {
  EXPECT_EQ(json::parse(Srv::simpleErrorBody("busy")), json({{"error", "busy"}}));
  EXPECT_EQ(json::parse(Srv::simpleErrorBody("failed", "x"))["message"], "x");
}

TEST(acceptedBody, ListsWarnings) {
  const std::vector<LS::Warning> w{{LS::WarningCode::MeanShift, "/nodes/station/0/ops/0", "m"}};
  const auto body{json::parse(Srv::acceptedBody(w))};
  EXPECT_EQ(body["state"], "running");
  EXPECT_EQ(body["warnings"][0]["code"], "mean_shift");
}

TEST(parseDetail, ParsesValidAndRejectsUnknown) {
  EXPECT_EQ(Srv::parseDetail(""), Srv::Detail::Summary);
  EXPECT_EQ(Srv::parseDetail("summary"), Srv::Detail::Summary);
  EXPECT_EQ(Srv::parseDetail("full"), Srv::Detail::Full);
  EXPECT_FALSE(Srv::parseDetail("verbose").has_value());
}

TEST(statusToJson, FormatsStatesAndNotFinishedBody) {
  const LS::JobStatus running{LS::JobState::Running, 3, 10, 0.35, ""};
  const auto s{json::parse(Srv::statusToJson(running))};
  EXPECT_EQ(s["state"], "running");
  EXPECT_EQ(s["repsDone"], 3);
  EXPECT_EQ(s["repsTotal"], 10);
  EXPECT_DOUBLE_EQ(s["fraction"].get<double>(), 0.35);
  EXPECT_FALSE(s.contains("message"));

  const auto nf{json::parse(Srv::notFinishedBody(running))};
  EXPECT_EQ(nf["error"], "not_finished");
  EXPECT_EQ(nf["status"]["state"], "running");

  const LS::JobStatus failed{LS::JobState::Failed, 1, 10, 0.1, "oom"};
  const auto fj{json::parse(Srv::statusToJson(failed))};
  EXPECT_EQ(fj["state"], "failed");
  EXPECT_EQ(fj["message"], "oom");
}

TEST(parseRequest, ReportsTooManyOnceForStationsAndOperations) {
  auto st{sample()};
  for (int i{}; i < 515; ++i)
    st["nodes"]["station"].push_back(st["nodes"]["station"][0]);
  const auto fs{failure(st)};
  const auto stCount{std::ranges::count_if(fs.diagnostics.issues, [](const LS::Issue& i) {
    return i.code == IssueCode::TooMany && i.path == "/nodes/station";
  })};
  EXPECT_EQ(stCount, 1);

  auto ops{sample()};
  for (int i{}; i < 1025; ++i)
    ops["operations"]["tag"].push_back(ops["operations"]["tag"][0]);
  const auto fo{failure(ops)};
  const auto opCount{std::ranges::count_if(fo.diagnostics.issues, [](const LS::Issue& i) {
    return i.code == IssueCode::TooMany && i.path == "/operations";
  })};
  const auto tagCount{std::ranges::count_if(fo.diagnostics.issues, [](const LS::Issue& i) {
    return i.code == IssueCode::TooMany && i.path == "/operations/tag";
  })};
  EXPECT_EQ(opCount, 1);
  EXPECT_EQ(tagCount, 0);
}
