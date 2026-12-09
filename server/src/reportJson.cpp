/// @file reportJson.cpp
/// @brief `srv.parser` writers of the report and status bodies (Specs §12).
module srv.parser;

import nlohmann.json;
import std;

namespace {

using oj = nlohmann::ordered_json;

double r6(double x) {
  if (!std::isfinite(x))
    return 0.0;
  const double r{std::round(x * 1e6) / 1e6};
  return r == 0.0 ? 0.0 : r; // no negative zero
}

oj metric(const LS::MetricStat& m) {
  if (m.count == 0 || std::isnan(m.mean))
    return nullptr;
  oj o{{"mean", r6(m.mean)}};
  if (m.count >= 2) {
    o["sd"] = r6(m.sd);
    o["half"] = r6(m.half);
  }
  return o;
}

oj metrics(std::span<const LS::MetricStat> ms) {
  oj a = oj::array();
  for (const auto& m : ms)
    a.push_back(metric(m));
  return a;
}

oj kindId(const LS::KindId& k) {
  return {{"kind", std::string{k.kind}}, {"id", k.id}};
}

oj vertex(const LS::StuckVertex& v) {
  return {{"kind", std::string{v.node.kind}}, {"id", v.node.id}, {"state", v.state}};
}

oj strings(const std::vector<std::string>& v) {
  oj a = oj::array();
  for (const auto& s : v)
    a.push_back(s);
  return a;
}

oj numbers(std::span<const double> v) {
  oj a = oj::array();
  for (const double x : v)
    a.push_back(r6(x));
  return a;
}

oj heatmap(const LS::Heatmap& h, std::size_t buckets) {
  const std::size_t rows{h.rows.size()};
  const std::size_t layers{h.layers.empty() ? 1 : h.layers.size()};
  const auto shape{[&](const std::vector<double>& flat) {
    oj outer = oj::array();
    for (std::size_t l{}; l < layers; ++l) {
      oj rowsArr = oj::array();
      for (std::size_t r{}; r < rows; ++r)
        rowsArr.push_back(numbers(std::span{flat}.subspan((l * rows + r) * buckets, buckets)));
      if (h.layers.empty())
        return rowsArr;
      outer.push_back(std::move(rowsArr));
    }
    return outer;
  }};
  oj o;
  o["id"] = h.name;
  if (!h.layers.empty())
    o["layers"] = strings(h.layers);
  oj rowIds = oj::array();
  for (const auto& r : h.rows)
    rowIds.push_back(kindId(r));
  o["rows"] = std::move(rowIds);
  if (h.name == "H5" || h.name == "H6")
    o["max"] = r6(h.max);
  o["data"] = shape(h.data);
  o["sd"] = shape(h.sd);
  return o;
}

oj diagnosisJson(const LS::DiagnosisBlock& d) {
  oj o;
  o["top"] = d.top ? kindId(*d.top) : oj(nullptr);
  oj joint = oj::array();
  for (const auto& k : d.joint)
    joint.push_back(kindId(k));
  o["joint"] = std::move(joint);
  oj findings = oj::array();
  for (const auto& f : d.findings) {
    oj fo;
    fo["code"] = std::string{f.code};
    fo["subject"] = f.subject ? kindId(*f.subject) : oj{{"kind", "line"}, {"id", nullptr}};
    if (f.slot)
      fo["slot"] = *f.slot;
    oj ev = oj::object();
    for (const auto& e : f.evidence) {
      if (e.isMetricList) {
        oj list = oj::array();
        for (const auto& [comp, stat] : e.metrics)
          list.push_back({{"kind", std::string{comp.kind}},
                          {"id", comp.id},
                          {"value", metric(stat)}});
        ev[e.name] = std::move(list);
        continue;
      }
      if (!e.isList) {
        ev[e.name] = r6(e.value);
        continue;
      }
      oj list = oj::array();
      for (const auto& [id, value] : e.list)
        list.push_back({{"id", id}, {"value", r6(value)}});
      ev[e.name] = std::move(list);
    }
    fo["evidence"] = std::move(ev);
    oj trace = oj::array();
    for (const auto& t : f.trace)
      trace.push_back(kindId(t));
    fo["trace"] = std::move(trace);
    if (f.hintCapacity)
      fo["hintCapacity"] = *f.hintCapacity;
    findings.push_back(std::move(fo));
  }
  o["findings"] = std::move(findings);
  oj ids = oj::array(), kinds = oj::array();
  for (const auto& dm : d.dominant) {
    ids.push_back(dm ? oj(dm->id) : oj(nullptr));
    kinds.push_back(dm ? oj(std::string{dm->kind}) : oj(nullptr));
  }
  o["dominant"] = {{"id", std::move(ids)}, {"kind", std::move(kinds)},
                   {"value", numbers(d.dominantValue)}};
  o["shiftIndex"] = r6(d.shiftIndex);
  return o;
}

std::string dump(const oj& j) {
  return j.dump(-1, ' ', false, oj::error_handler_t::replace);
}

oj statusObject(const LS::JobStatus& s) {
  oj o{{"state", std::string{LS::jobStateName(s.state)}},
       {"repsDone", s.repsDone},
       {"repsTotal", s.repsTotal},
       {"fraction", r6(s.fraction)}};
  if (s.state == LS::JobState::Failed)
    o["message"] = s.message;
  return o;
}

} // namespace

namespace Srv {

std::optional<Detail> parseDetail(std::string_view text) noexcept {
  if (text.empty() || text == "summary")
    return Detail::Summary;
  if (text == "full")
    return Detail::Full;
  return std::nullopt;
}

std::string statusToJson(const LS::JobStatus& status) { return dump(statusObject(status)); }

std::string notFinishedBody(const LS::JobStatus& status) {
  return dump(oj{{"error", "not_finished"}, {"status", statusObject(status)}});
}

std::string reportToJson(const LS::Report& r, Detail detail) {
  const bool full{detail == Detail::Full};
  const bool S{r.stats};
  oj j;
  j["reportVersion"] = 1;
  j["status"] = r.deadlock ? "deadlock" : "ok";
  j["run"] = {{"seed", r.run.seed},
              {"replications", r.run.replications},
              {"used", r.used},
              {"deadlocked", r.deadlocked},
              {"horizon", r.run.horizon},
              {"warmupTicks", r.run.warmupTicks},
              {"windowTicks", r.run.windowTicks},
              {"tickMs", LS::tickMs},
              {"confidence", r.run.confidence},
              {"bucketTicks", r.run.bucketWidth},
              {"bucketCount", r.run.bucketCount},
              {"firstMeasuredBucket", r.run.firstMeasuredBucket}};
  oj warnings = oj::array();
  for (const auto& w : r.warnings)
    warnings.push_back(
        {{"code", std::string{LS::codeName(w.code)}}, {"path", w.path}, {"message", w.message}});
  j["warnings"] = std::move(warnings);
  oj errors = oj::array();
  if (!r.deadlockReplications.empty()) {
    oj details = oj::array();
    for (const auto& d : r.deadlockDetails) {
      oj stuck = oj::array(), path = oj::array();
      for (const auto& v : d.stuck)
        stuck.push_back(vertex(v));
      for (const auto& v : d.path)
        path.push_back(vertex(v));
      details.push_back({{"replication", d.replication},
                         {"deadlockAt", d.deadlockAt},
                         {"stuck", std::move(stuck)},
                         {d.cycle ? "cycle" : "chain", std::move(path)}});
    }
    errors.push_back({{"code", "deadlock"},
                      {"replications", r.deadlockReplications},
                      {"details", std::move(details)}});
  }
  j["errors"] = std::move(errors);
  j["integrity"] = {{"ok", r.integrityOk}};
  if (r.firstBadReplication)
    j["integrity"]["firstBadReplication"] = *r.firstBadReplication;
  j["hints"] = {{"moreReplications", r.moreReplications},
                {"suggestedReplications", r.suggestedReplications},
                {"warmupTooShort", r.warmupTooShort},
                {"horizonTooShort", r.horizonTooShort},
                {"suggestedWarmupTicks", r.suggestedWarmupTicks}};
  if (S)
    j["line"] = {{"finished", metric(r.line.finished)},
                 {"throughput", metric(r.line.throughput)},
                 {"wip", metric(r.line.wip)},
                 {"leadTicks", metric(r.line.leadTicks)},
                 {"leadMaxTicks", metric(r.line.leadMaxTicks)},
                 {"finishedMin", r.line.finishedMin},
                 {"finishedMax", r.line.finishedMax},
                 {"relHalfWidth", r6(r.line.relHalfWidth)}};
  else
    j["line"] = nullptr;
  if (S) {
    oj ranking = oj::array();
    const std::size_t n{full ? r.ranking.size()
                             : std::min(r.ranking.size(), LS::summaryRankingMax)};
    for (std::size_t i{}; i < n; ++i) {
      const auto& e{r.ranking[i]};
      ranking.push_back({{"rank", e.rank},
                         {"kind", std::string{e.component.kind}},
                         {"id", e.component.id},
                         {"activePeriodTicks", metric(e.activePeriodTicks)},
                         {"activeShare", r6(e.activeShare)},
                         {"joint", e.joint}});
    }
    j["ranking"] = std::move(ranking);
  } else {
    j["ranking"] = nullptr;
  }
  const auto stat{[&](const LS::MetricStat& m) { return S ? metric(m) : oj(nullptr); }};
  const auto stats{[&](std::span<const LS::MetricStat> m) { return S ? metrics(m) : oj(nullptr); }};
  oj sources = oj::array();
  for (const auto& s : r.sources)
    sources.push_back({{"id", s.id}, {"rate", stat(s.rate)}});
  j["sources"] = std::move(sources);
  oj splitters = oj::array();
  for (const auto& s : r.splitters)
    splitters.push_back({{"id", s.id},
                         {"policy", std::string{s.policy}},
                         {"outputs", strings(s.outputs)},
                         {"share", stats(s.share)}});
  j["splitters"] = std::move(splitters);
  oj mergers = oj::array();
  for (const auto& g : r.mergers)
    mergers.push_back({{"id", g.id},
                       {"policy", std::string{g.policy}},
                       {"inputs", strings(g.inputs)},
                       {"output", g.output},
                       {"share", stats(g.share)}});
  j["mergers"] = std::move(mergers);
  oj stations = oj::array();
  for (const auto& s : r.stations) {
    oj slots = oj::array();
    for (const auto& sl : s.slots)
      slots.push_back(
          {{"itemId", sl.itemId}, {"tags", strings(sl.tags)}, {"candidates", strings(sl.candidates)}});
    stations.push_back({{"id", s.id},
                        {"level", s.level},
                        {"inputs", strings(s.inputs)},
                        {"output", s.output},
                        {"slots", std::move(slots)},
                        {"utilization", stat(s.utilization)},
                        {"blocked", stat(s.blocked)},
                        {"starved", stat(s.starved)},
                        {"starvedExclusive", stats(s.starvedExclusive)},
                        {"starvedAny", stats(s.starvedAny)},
                        {"jobRate", stat(s.jobRate)},
                        {"meanJobTicks", stat(s.meanJobTicks)},
                        {"nominalJobTicks", r6(s.nominalJobTicks)},
                        {"activePeriodTicks", stat(s.activePeriodTicks)}});
  }
  j["stations"] = std::move(stations);
  oj sinks = oj::array();
  for (const auto& s : r.sinks)
    sinks.push_back({{"id", s.id}, {"rate", stat(s.rate)}});
  j["sinks"] = std::move(sinks);
  oj belts = oj::array();
  for (const auto& b : r.belts)
    belts.push_back({{"id", b.id},
                     {"from", b.from},
                     {"to", b.to},
                     {"capacity", b.capacity},
                     {"travelTicks", b.travelTicks},
                     {"occupancy", stat(b.occupancy)},
                     {"fillRatio", stat(b.fillRatio)},
                     {"available", stat(b.available)},
                     {"full", stat(b.full)},
                     {"empty", stat(b.empty)},
                     {"backlog", stat(b.backlog)},
                     {"transitLimited", stat(b.transitLimited)},
                     {"limit", stat(b.limit)},
                     {"flow", stat(b.flow)},
                     {"saturation", stat(b.saturation)},
                     {"sojournTicks", stat(b.sojournTicks)},
                     {"activePeriodTicks", stat(b.activePeriodTicks)}});
  j["belts"] = std::move(belts);
  j["diagnosis"] = S ? diagnosisJson(r.diagnosis) : oj(nullptr);
  if (full) {
    if (S) {
      oj series{{"bucketTicks", r.run.bucketWidth},
                {"bucketCount", r.run.bucketCount},
                {"firstMeasuredBucket", r.run.firstMeasuredBucket},
                {"bucketEndTicks", r.series.bucketEndTicks}};
      oj matrices = oj::array();
      for (const auto& h : r.series.matrices)
        matrices.push_back(heatmap(h, r.series.bucketEndTicks.size()));
      series["matrices"] = std::move(matrices);
      j["series"] = std::move(series);
    } else {
      j["series"] = nullptr;
    }
    oj fin = oj::array();
    for (const auto& f : r.finished)
      fin.push_back(f ? oj(*f) : oj(nullptr));
    j["replications"] = {{"finished", std::move(fin)}};
  }
  return dump(j);
}

} // namespace Srv
