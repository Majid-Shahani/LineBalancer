/// @file contractTests.cpp
/// @brief L6 contract fixture runner and report JSON shape tests (Specs §3, §12, §13.8).
#include "testSupport.hpp"

import srv.parser;
import srv.diagnostics;
import LineSimulator;
import nlohmann.json;
import std;

#include "models.hpp"

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

bool isExpectFile(const fs::path& p) {
  const std::string name{p.filename().string()};
  return name.ends_with(".expect.json");
}

std::vector<fs::path> sortedJsonFixtures(const fs::path& dir) {
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(dir)) {
    if (!entry.is_regular_file())
      continue;
    const auto p{entry.path()};
    if (p.extension() == ".json" && !isExpectFile(p))
      files.push_back(p);
  }
  std::ranges::sort(files);
  return files;
}

fs::path expectPathFor(const fs::path& fixture) {
  return fixture.parent_path() / (fixture.stem().string() + ".expect.json");
}

void expectKeys(const json& obj, std::initializer_list<const char*> keys, std::string_view label) {
  ASSERT_TRUE(obj.is_object()) << label;
  for (const char* k : keys)
    EXPECT_TRUE(obj.contains(k)) << label << " missing key '" << k << "'";
}

void expectMetric(const json& m, bool allowMultiRep, std::string_view label) {
  ASSERT_TRUE(m.is_object()) << label;
  EXPECT_TRUE(m.contains("mean")) << label;
  if (allowMultiRep) {
    EXPECT_TRUE(m.contains("sd")) << label;
    EXPECT_TRUE(m.contains("half")) << label;
  }
}

std::shared_ptr<const LS::Report> runModel(const LS::Model& m) {
  auto c{LS::compile(m)};
  EXPECT_TRUE(c.has_value());
  if (!c)
    return nullptr;
  LS::Runner runner{{.maxWorkers = 2}};
  auto started{runner.start(std::make_shared<const LS::Compilation>(std::move(*c)))};
  EXPECT_TRUE(started.has_value());
  runner.wait();
  auto res{runner.result()};
  EXPECT_TRUE(res.has_value());
  return res ? *res : nullptr;
}

} // namespace

TEST(Contract, ValidFixturesParseAndCompileWithExpectedWarnings) {
  const fs::path validDir{fs::path{LB_TEST_DATA_DIR} / "valid"};
  const auto fixtures{sortedJsonFixtures(validDir)};
  ASSERT_FALSE(fixtures.empty());

  for (const auto& path : fixtures) {
    const auto raw{lbtest::readFile(path.string())};
    const auto parsed{Srv::parseRequest(raw)};
    ASSERT_TRUE(parsed.has_value()) << path.filename().string() << ": parse failed";
    const auto compiled{LS::compile(*parsed)};
    ASSERT_TRUE(compiled.has_value()) << path.filename().string() << ": compile failed";

    const auto expPath{expectPathFor(path)};
    if (fs::exists(expPath)) {
      const auto exp{json::parse(lbtest::readFile(expPath.string()))};
      if (exp.contains("warnings")) {
        for (const auto& ew : exp["warnings"]) {
          const std::string code{ew["code"].get<std::string>()};
          const std::string wpath{ew["path"].get<std::string>()};
          const bool found{std::ranges::any_of(compiled->warnings, [&](const LS::Warning& w) {
            return LS::codeName(w.code) == code && w.path == wpath;
          })};
          EXPECT_TRUE(found) << path.filename().string() << " missing warning " << code
                             << " at " << wpath;
        }
      }
    }
  }
}

TEST(Contract, InvalidFixturesMatchExpectationsAndCoverAllCodes) {
  const fs::path invalidDir{fs::path{LB_TEST_DATA_DIR} / "invalid"};
  const auto fixtures{sortedJsonFixtures(invalidDir)};
  ASSERT_GE(fixtures.size(), LS::issueCodeCount);

  std::set<std::string> coveredCodes;
  for (const auto& path : fixtures) {
    const auto expPath{expectPathFor(path)};
    ASSERT_TRUE(fs::exists(expPath)) << "Missing sidecar " << expPath.string();
    const auto exp{json::parse(lbtest::readFile(expPath.string()))};
    const int expectedStatus{exp["httpStatus"].get<int>()};

    const auto raw{lbtest::readFile(path.string())};
    const auto parsed{Srv::parseRequest(raw)};
    int actualStatus{};
    LS::Diagnostics diag;
    std::string bodyStr;

    if (!parsed) {
      actualStatus = Srv::httpStatus(parsed.error().kind);
      diag = parsed.error().diagnostics;
      bodyStr = Srv::errorBody(parsed.error());
    } else {
      const auto compiled{LS::compile(*parsed)};
      ASSERT_FALSE(compiled.has_value())
          << path.filename().string() << " unexpectedly compiled cleanly";
      actualStatus = 422;
      diag = compiled.error();
      bodyStr = Srv::errorBody(Srv::ParseFailure{Srv::JSONError::Invalid, diag});
    }

    EXPECT_EQ(actualStatus, expectedStatus) << path.filename().string();
    const auto body{json::parse(bodyStr)};
    expectKeys(body, {"error", "issues"}, path.filename().string());
    ASSERT_TRUE(body["issues"].is_array()) << path.filename().string();
    ASSERT_FALSE(body["issues"].empty()) << path.filename().string();

    for (const auto& ei : exp["issues"]) {
      const std::string code{ei["code"].get<std::string>()};
      const std::string ipath{ei["path"].get<std::string>()};
      coveredCodes.insert(code);
      const bool found{std::ranges::any_of(diag.issues, [&](const LS::Issue& i) {
        return LS::codeName(i.code) == code && i.path == ipath;
      })};
      EXPECT_TRUE(found) << path.filename().string() << ": expected " << code << " at '"
                         << ipath << "', first actual was " << LS::codeName(diag.issues[0].code)
                         << " at '" << diag.issues[0].path << "'";
    }
  }

  for (const LS::IssueCode c : LS::allIssueCodes()) {
    const std::string name{LS::codeName(c)};
    EXPECT_TRUE(coveredCodes.contains(name)) << "No invalid fixture covers IssueCode::" << name;
  }
}

TEST(Contract, SampleLineReportShapeSummaryAndFull) {
  auto parsed{Srv::parseRequest(lbtest::readFile(lbtest::dataPath("valid/sample_line.json")))};
  ASSERT_TRUE(parsed.has_value());
  parsed->run.horizon = 3153600;
  parsed->run.warmup = 63072;
  parsed->run.replications = 4;

  const auto rep{runModel(*parsed)};
  ASSERT_TRUE(rep);

  const auto summary{json::parse(Srv::reportToJson(*rep, Srv::Detail::Summary))};
  const auto full{json::parse(Srv::reportToJson(*rep, Srv::Detail::Full))};

  for (const auto* doc : {&summary, &full}) {
    const auto& j{*doc};
    expectKeys(j,
               {"reportVersion", "status", "run", "warnings", "errors", "integrity", "hints",
                "line", "ranking", "sources", "splitters", "mergers", "stations", "sinks",
                "belts", "diagnosis"},
               "report");
    EXPECT_EQ(j["reportVersion"], 1);
    EXPECT_EQ(j["status"], "ok");
    EXPECT_TRUE(j["errors"].is_array() && j["errors"].empty());
    EXPECT_EQ(j["integrity"]["ok"], true);

    expectKeys(j["run"],
               {"seed", "replications", "used", "deadlocked", "horizon", "warmupTicks",
                "windowTicks", "tickMs", "confidence", "bucketTicks", "bucketCount",
                "firstMeasuredBucket"},
               "run");
    EXPECT_EQ(j["run"]["replications"], 4);
    EXPECT_EQ(j["run"]["used"], 4);
    EXPECT_EQ(j["run"]["deadlocked"], 0);
    EXPECT_EQ(j["run"]["tickMs"], 10);

    expectKeys(j["hints"],
               {"moreReplications", "suggestedReplications", "warmupTooShort", "horizonTooShort",
                "suggestedWarmupTicks"},
               "hints");
    expectKeys(j["line"],
               {"finished", "throughput", "wip", "leadTicks", "leadMaxTicks", "finishedMin",
                "finishedMax", "relHalfWidth"},
               "line");
    expectMetric(j["line"]["finished"], true, "line.finished");
    expectMetric(j["line"]["throughput"], true, "line.throughput");

    ASSERT_TRUE(j["ranking"].is_array() && !j["ranking"].empty());
    expectKeys(j["ranking"][0],
               {"rank", "kind", "id", "activePeriodTicks", "activeShare", "joint"}, "ranking[0]");

    ASSERT_EQ(j["sources"].size(), 2u);
    expectKeys(j["sources"][0], {"id", "rate"}, "sources[0]");
    ASSERT_EQ(j["splitters"].size(), 1u);
    expectKeys(j["splitters"][0], {"id", "policy", "outputs", "share"}, "splitters[0]");
    ASSERT_TRUE(j["mergers"].is_array());
    ASSERT_EQ(j["stations"].size(), 3u);
    expectKeys(j["stations"][0],
               {"id", "level", "inputs", "output", "slots", "utilization", "blocked", "starved",
                "starvedExclusive", "starvedAny", "jobRate", "meanJobTicks", "nominalJobTicks",
                "activePeriodTicks"},
               "stations[0]");
    ASSERT_FALSE(j["stations"][0]["slots"].empty());
    expectKeys(j["stations"][0]["slots"][0], {"itemId", "tags", "candidates"}, "slots[0]");

    ASSERT_EQ(j["sinks"].size(), 1u);
    expectKeys(j["sinks"][0], {"id", "rate"}, "sinks[0]");
    ASSERT_EQ(j["belts"].size(), 7u);
    expectKeys(j["belts"][0],
               {"id", "from", "to", "capacity", "travelTicks", "occupancy", "fillRatio",
                "available", "full", "empty", "backlog", "transitLimited", "limit", "flow",
                "saturation", "sojournTicks", "activePeriodTicks"},
               "belts[0]");
    expectKeys(j["diagnosis"], {"top", "joint", "findings", "dominant", "shiftIndex"},
               "diagnosis");
    expectKeys(j["diagnosis"]["dominant"], {"id", "kind", "value"}, "diagnosis.dominant");
  }

  // Summary omits series & replications; full includes both.
  EXPECT_FALSE(summary.contains("series"));
  EXPECT_FALSE(summary.contains("replications"));
  EXPECT_LE(summary["ranking"].size(), LS::summaryRankingMax);

  ASSERT_TRUE(full.contains("series") && full["series"].is_object());
  expectKeys(full["series"],
             {"bucketTicks", "bucketCount", "firstMeasuredBucket", "bucketEndTicks", "matrices"},
             "series");
  const std::size_t buckets{full["series"]["bucketEndTicks"].size()};
  EXPECT_EQ(buckets, full["series"]["bucketCount"].get<std::size_t>());
  ASSERT_EQ(full["series"]["matrices"].size(), 6u);

  const std::array<std::string_view, 6> expectedIds{"H1", "H2", "H3", "H4", "H5", "H6"};
  for (std::size_t i{}; i < 6; ++i) {
    const auto& hm{full["series"]["matrices"][i]};
    EXPECT_EQ(hm["id"].get<std::string>(), expectedIds[i]);
    EXPECT_TRUE(hm.contains("rows") && hm.contains("data") && hm.contains("sd"));
    const bool hasLayers{i == 0};
    EXPECT_EQ(hm.contains("layers"), hasLayers) << expectedIds[i];
    const bool hasMax{i >= 4};
    EXPECT_EQ(hm.contains("max"), hasMax) << expectedIds[i];
    if (hasLayers) {
      ASSERT_EQ(hm["data"].size(), hm["layers"].size());
      ASSERT_EQ(hm["data"][0].size(), hm["rows"].size());
      EXPECT_EQ(hm["data"][0][0].size(), buckets);
    } else {
      ASSERT_EQ(hm["data"].size(), hm["rows"].size());
      EXPECT_EQ(hm["data"][0].size(), buckets);
    }
  }

  ASSERT_TRUE(full.contains("replications"));
  ASSERT_EQ(full["replications"]["finished"].size(), 4u);
  for (const auto& f : full["replications"]["finished"])
    EXPECT_TRUE(f.is_number_unsigned());
}

TEST(Contract, AllDeadlockReportShape) {
  const auto rep{runModel(lbtest::jam())};
  ASSERT_TRUE(rep);
  const auto full{json::parse(Srv::reportToJson(*rep, Srv::Detail::Full))};

  EXPECT_EQ(full["status"], "deadlock");
  EXPECT_EQ(full["run"]["replications"], 3);
  EXPECT_EQ(full["run"]["used"], 0);
  EXPECT_EQ(full["run"]["deadlocked"], 3);
  EXPECT_TRUE(full["line"].is_null());
  EXPECT_TRUE(full["ranking"].is_null());
  EXPECT_TRUE(full["diagnosis"].is_null());
  EXPECT_TRUE(full["series"].is_null());
  EXPECT_TRUE(full["stations"][0]["utilization"].is_null());
  EXPECT_TRUE(full["belts"][0]["occupancy"].is_null());

  ASSERT_EQ(full["errors"].size(), 1u);
  EXPECT_EQ(full["errors"][0]["code"], "deadlock");
  EXPECT_EQ(full["errors"][0]["replications"], json::array({0, 1, 2}));
  ASSERT_EQ(full["errors"][0]["details"].size(), 3u);
  for (const auto& d : full["errors"][0]["details"]) {
    expectKeys(d, {"replication", "deadlockAt", "stuck"}, "deadlock detail");
    EXPECT_TRUE(d.contains("cycle") || d.contains("chain"));
  }

  ASSERT_EQ(full["replications"]["finished"].size(), 3u);
  for (const auto& f : full["replications"]["finished"])
    EXPECT_TRUE(f.is_null());
}

TEST(Contract, PartialDeadlockReportShape) {
  // Stochastic jam: M prioritizes bD (from D) over bQ (from Q). Whenever D takes longer
  // than M's 100-tick cycle twice in a row before S clears bM (cap 2), bM fills with two
  // bolted-only units and deadlocks; other replications survive the short horizon.
  LS::Model m;
  m.items = {{"part", {"drilled", "bolted", "joined"}}, {"product", {}}};
  m.transforms = {{"finish", lbtest::req("part", {"drilled", "joined"}), "product", {}}};
  m.tags = {{"drill", lbtest::req("part"), {"drilled"}},
            {"mark", lbtest::req("part"), {"bolted"}}};
  m.attaches = {
      {"join", lbtest::req("part", {"drilled"}), {lbtest::req("part", {"bolted"})}, {"joined"}}};
  m.sources = {{"P", "part", "bP"}, {"Q", "part", "bQ"}};
  m.stations = {
      {"D", {"bP"}, "bD", LS::InputPolicy::FirstBlocked, {{"drill", 90, 25, LS::Dist::Normal}}},
      {"M", {"bD", "bQ"}, "bM", LS::InputPolicy::Priority, {{"mark", 100, 0}}},
      {"S", {"bM"}, "bS", LS::InputPolicy::FirstBlocked, {{"join", 50, 0}, {"finish", 50, 0}}},
  };
  m.sinks = {{"out", {"bS"}, lbtest::req("product")}};
  m.belts = {lbtest::belt("bP", "P", "D"), lbtest::belt("bQ", "Q", "M"),
             lbtest::belt("bD", "D", "M", 1, 2), lbtest::belt("bM", "M", "S", 1, 2),
             lbtest::belt("bS", "S", "out")};
  m.run = {.seed = 12345, .replications = 40, .horizon = 1200, .warmup = 200, .confidence = 95};

  const auto rep{runModel(m)};
  ASSERT_TRUE(rep);
  const auto full{json::parse(Srv::reportToJson(*rep, Srv::Detail::Full))};

  const auto used{full["run"]["used"].get<std::uint16_t>()};
  const auto deadlocked{full["run"]["deadlocked"].get<std::uint16_t>()};
  EXPECT_EQ(full["status"], "deadlock");
  EXPECT_GT(used, 0u);
  EXPECT_GT(deadlocked, 0u);
  EXPECT_EQ(used + deadlocked, 40u);

  // Statistics are still computed over the surviving replications.
  EXPECT_TRUE(full["line"].is_object());
  EXPECT_TRUE(full["ranking"].is_array());
  EXPECT_TRUE(full["diagnosis"].is_object());
  EXPECT_TRUE(full["series"].is_object());

  ASSERT_EQ(full["errors"].size(), 1u);
  EXPECT_EQ(full["errors"][0]["code"], "deadlock");
  const auto& deadReps{full["errors"][0]["replications"]};
  EXPECT_EQ(deadReps.size(), deadlocked);

  // `replications.finished[i]` is null iff `i` is in `errors[0].replications`.
  std::set<std::uint16_t> deadSet;
  for (const auto& idx : deadReps)
    deadSet.insert(idx.get<std::uint16_t>());
  ASSERT_EQ(full["replications"]["finished"].size(), 40u);
  for (std::uint16_t i{}; i < 40; ++i) {
    const auto& slot{full["replications"]["finished"][i]};
    if (deadSet.contains(i))
      EXPECT_TRUE(slot.is_null()) << "rep " << i;
    else
      EXPECT_TRUE(slot.is_number_unsigned()) << "rep " << i;
  }
}
