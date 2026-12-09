/// @file parser.cpp
/// @brief Implementation of `srv.parser`: syntax and structure phases and the
///        JSON writers.
module srv.parser;

import nlohmann.json;
import std;

namespace {

using json = nlohmann::json;
using LS::IssueCode;

// nlohmann reports the 1-based index of the last byte it read.
LS::ErrorPos locate(std::string_view text, std::size_t byte) {
  const std::size_t offset{byte == 0 ? 0 : std::min(byte - 1, text.size())};
  const auto before{text.substr(0, offset)};
  const auto lastNl{before.rfind('\n')};
  return {
      .offset = offset,
      .line = 1 + static_cast<std::size_t>(std::ranges::count(before, '\n')),
      .column = lastNl == std::string_view::npos ? offset + 1 : offset - lastNl,
  };
}

std::string cleanMessage(std::string msg) {
  if (msg.starts_with("[json.exception")) {
    if (const auto p{msg.find("] ")}; p != std::string::npos)
      msg.erase(0, p + 2);
  }
  return msg;
}

/// JSON Pointer escaping of one reference token (RFC 6901).
std::string escapeToken(std::string_view key) {
  std::string out;
  out.reserve(key.size());
  for (const char c : key) {
    if (c == '~')
      out += "~0";
    else if (c == '/')
      out += "~1";
    else
      out += c;
  }
  return out;
}

bool isIdChar(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '_';
}

bool validId(std::string_view s) {
  if (s.empty() || s.size() > LS::maxIdLength)
    return false;
  const char f{s.front()};
  if (!((f >= 'A' && f <= 'Z') || (f >= 'a' && f <= 'z')))
    return false;
  return std::ranges::all_of(s, isIdChar);
}

/// Walks the parsed document once and collects every structural issue.
/// A value of the wrong type is reported once and its children are skipped.
class Walker {
public:
  explicit Walker(LS::Diagnostics& d) : d_{d} {}

  void add(IssueCode c, std::string path, std::string msg) {
    d_.add(c, std::move(path), std::move(msg));
  }

  /// Check that `j` is an object; report its unknown keys alphabetically.
  bool object(const json& j, const std::string& path,
              std::initializer_list<std::string_view> keys) {
    if (!j.is_object()) {
      add(IssueCode::WrongType, path, "expected an object");
      return false;
    }
    // Object keys iterate alphabetically (std::map).
    for (auto it{j.begin()}; it != j.end(); ++it) {
      const std::string& k{it.key()};
      if (std::ranges::find(keys, std::string_view{k}) == keys.end())
        add(IssueCode::UnknownKey, path + "/" + escapeToken(k),
            "unknown key '" + k + "'");
    }
    return true;
  }

  /// Return the member, reporting `missing_key` when required and absent.
  const json* field(const json& obj, std::string_view key,
                    const std::string& path, bool required) {
    const auto it{obj.find(key)};
    if (it == obj.end()) {
      if (required)
        add(IssueCode::MissingKey, path + "/" + std::string{key},
            "missing required key '" + std::string{key} + "'");
      return nullptr;
    }
    return &*it;
  }

  std::optional<std::uint64_t> uintValue(const json& v, const std::string& p,
                                         std::uint64_t lo, std::uint64_t hi) {
    if (!v.is_number_integer()) {
      add(IssueCode::WrongType, p, "expected an integer literal");
      return std::nullopt;
    }
    std::uint64_t x{};
    if (v.is_number_unsigned()) {
      x = v.get<std::uint64_t>();
    } else {
      const auto s{v.get<std::int64_t>()};
      if (s < 0) {
        add(IssueCode::OutOfRange, p,
            std::format("must be in {}..{}", lo, hi));
        return std::nullopt;
      }
      x = static_cast<std::uint64_t>(s);
    }
    if (x < lo || x > hi) {
      add(IssueCode::OutOfRange, p, std::format("must be in {}..{}", lo, hi));
      return std::nullopt;
    }
    return x;
  }

  std::optional<std::uint64_t> uintField(const json& obj, std::string_view key,
                                         const std::string& path,
                                         std::uint64_t lo, std::uint64_t hi,
                                         bool required = true) {
    const json* v{field(obj, key, path, required)};
    if (v == nullptr)
      return std::nullopt;
    return uintValue(*v, path + "/" + std::string{key}, lo, hi);
  }

  std::string idValue(const json& v, const std::string& p) {
    if (!v.is_string()) {
      add(IssueCode::WrongType, p, "expected a string id");
      return {};
    }
    auto s{v.get<std::string>()};
    if (!validId(s))
      add(IssueCode::BadId, p,
          "id must match ^[A-Za-z][A-Za-z0-9_]{0,63}$");
    return s;
  }

  std::string idField(const json& obj, std::string_view key,
                      const std::string& path) {
    const json* v{field(obj, key, path, true)};
    if (v == nullptr)
      return {};
    return idValue(*v, path + "/" + std::string{key});
  }

  std::vector<std::string> idArrayField(const json& obj, std::string_view key,
                                        const std::string& path, bool required,
                                        std::size_t lo, std::size_t hi,
                                        bool unique) {
    std::vector<std::string> out;
    const json* v{field(obj, key, path, required)};
    if (v == nullptr)
      return out;
    const std::string p{path + "/" + std::string{key}};
    if (!v->is_array()) {
      add(IssueCode::WrongType, p, "expected an array");
      return out;
    }
    checkSize(v->size(), p, lo, hi);
    out.reserve(v->size());
    for (std::size_t i{}; i < v->size(); ++i) {
      const std::string ep{p + "/" + std::to_string(i)};
      auto s{idValue((*v)[i], ep)};
      if (unique && !s.empty() && std::ranges::find(out, s) != out.end())
        add(IssueCode::DuplicateEntry, ep, "'" + s + "' is listed twice");
      out.push_back(std::move(s));
    }
    return out;
  }

  void checkSize(std::size_t n, const std::string& p, std::size_t lo,
                 std::size_t hi) {
    if (n < lo)
      add(IssueCode::TooFew, p, std::format("needs at least {} entries", lo));
    else if (n > hi)
      add(IssueCode::TooMany, p, std::format("allows at most {} entries", hi));
  }

  template <typename E, std::size_t N>
  E enumField(const json& obj, std::string_view key, const std::string& path,
              const std::array<std::pair<std::string_view, E>, N>& options,
              E fallback) {
    const json* v{field(obj, key, path, false)};
    if (v == nullptr)
      return fallback;
    const std::string p{path + "/" + std::string{key}};
    if (!v->is_string()) {
      add(IssueCode::WrongType, p, "expected a string");
      return fallback;
    }
    const auto s{v->get<std::string>()};
    for (const auto& [name, value] : options)
      if (name == s)
        return value;
    std::string allowed;
    for (const auto& [name, value] : options)
      allowed += (allowed.empty() ? "" : ", ") + std::string{name};
    add(IssueCode::BadEnum, p, "must be one of: " + allowed);
    return fallback;
  }

  /// Iterate an array field, calling `fn(element, path)` for each element.
  template <typename Fn>
  void arrayField(const json& obj, std::string_view key,
                  const std::string& path, std::size_t lo, std::size_t hi,
                  Fn&& fn) {
    const json* v{field(obj, key, path, true)};
    if (v == nullptr)
      return;
    const std::string p{path + "/" + std::string{key}};
    if (!v->is_array()) {
      add(IssueCode::WrongType, p, "expected an array");
      return;
    }
    checkSize(v->size(), p, lo, hi);
    for (std::size_t i{}; i < v->size(); ++i)
      fn((*v)[i], p + "/" + std::to_string(i));
  }

  LS::Requirement requirement(const json& j, const std::string& p) {
    LS::Requirement r;
    if (!object(j, p, {"itemId", "tags"}))
      return r;
    r.itemId = idField(j, "itemId", p);
    r.tags = idArrayField(j, "tags", p, false, 0, LS::maxTagsPerItem, true);
    return r;
  }

  LS::Requirement requirementField(const json& obj, std::string_view key,
                                   const std::string& path) {
    const json* v{field(obj, key, path, true)};
    if (v == nullptr)
      return {};
    return requirement(*v, path + "/" + std::string{key});
  }

  std::vector<LS::Requirement> requirementArray(const json& obj,
                                                std::string_view key,
                                                const std::string& path,
                                                bool required, std::size_t lo) {
    std::vector<LS::Requirement> out;
    const json* v{field(obj, key, path, required)};
    if (v == nullptr)
      return out;
    const std::string p{path + "/" + std::string{key}};
    if (!v->is_array()) {
      add(IssueCode::WrongType, p, "expected an array");
      return out;
    }
    checkSize(v->size(), p, lo, LS::maxConsumesPerOp);
    for (std::size_t i{}; i < v->size(); ++i)
      out.push_back(requirement((*v)[i], p + "/" + std::to_string(i)));
    return out;
  }

private:
  LS::Diagnostics& d_;
};

constexpr std::array<std::pair<std::string_view, LS::OutputPolicy>, 4>
    outputPolicies{{{"shortestQueue", LS::OutputPolicy::ShortestQueue},
                    {"roundRobin", LS::OutputPolicy::RoundRobin},
                    {"random", LS::OutputPolicy::Random},
                    {"fillFirst", LS::OutputPolicy::FillFirst}}};

constexpr std::array<std::pair<std::string_view, LS::InputPolicy>, 4>
    inputPolicies{{{"firstBlocked", LS::InputPolicy::FirstBlocked},
                   {"oldestFirst", LS::InputPolicy::OldestFirst},
                   {"roundRobin", LS::InputPolicy::RoundRobin},
                   {"priority", LS::InputPolicy::Priority}}};

constexpr std::array<std::pair<std::string_view, LS::Dist>, 2> dists{
    {{"normal", LS::Dist::Normal}, {"lognormal", LS::Dist::Lognormal}}};

std::size_t arraySize(const json& obj, std::string_view key) {
  const auto it{obj.find(key)};
  return it != obj.end() && it->is_array() ? it->size() : 0;
}

void walkOperations(Walker& w, const json& ops, LS::Model& m) {
  const std::string p{"/operations"};
  if (!w.object(ops, p, {"transform", "tag", "attach"}))
    return;
  constexpr std::size_t unbounded{std::numeric_limits<std::size_t>::max()};
  w.arrayField(ops, "transform", p, 0, unbounded,
               [&](const json& j, const std::string& ep) {
                 LS::TransformOp op;
                 if (w.object(j, ep, {"id", "needs", "output", "consumes"})) {
                   op.id = w.idField(j, "id", ep);
                   op.needs = w.requirementField(j, "needs", ep);
                   op.output = w.idField(j, "output", ep);
                   op.consumes = w.requirementArray(j, "consumes", ep, false, 0);
                 }
                 m.transforms.push_back(std::move(op));
               });
  w.arrayField(ops, "tag", p, 0, unbounded,
               [&](const json& j, const std::string& ep) {
                 LS::TagOp op;
                 if (w.object(j, ep, {"id", "needs", "adds"})) {
                   op.id = w.idField(j, "id", ep);
                   op.needs = w.requirementField(j, "needs", ep);
                   op.adds = w.idArrayField(j, "adds", ep, true, 1,
                                            LS::maxTagsPerItem, true);
                 }
                 m.tags.push_back(std::move(op));
               });
  w.arrayField(ops, "attach", p, 0, unbounded,
               [&](const json& j, const std::string& ep) {
                 LS::AttachOp op;
                 if (w.object(j, ep, {"id", "needs", "consumes", "adds"})) {
                   op.id = w.idField(j, "id", ep);
                   op.needs = w.requirementField(j, "needs", ep);
                   op.consumes = w.requirementArray(j, "consumes", ep, true, 1);
                   op.adds = w.idArrayField(j, "adds", ep, true, 1,
                                            LS::maxTagsPerItem, true);
                 }
                 m.attaches.push_back(std::move(op));
               });
  const std::size_t total{arraySize(ops, "transform") + arraySize(ops, "tag") +
                          arraySize(ops, "attach")};
  if (total > LS::maxOperations)
    w.add(IssueCode::TooMany, p,
          std::format("at most {} operations in total", LS::maxOperations));
}

void walkNodes(Walker& w, const json& nodes, LS::Model& m) {
  const std::string p{"/nodes"};
  if (!w.object(nodes,
                p, {"source", "splitter", "merger", "station", "sink", "belt"}))
    return;
  constexpr std::size_t unbounded{std::numeric_limits<std::size_t>::max()};
  w.arrayField(nodes, "source", p, 1, unbounded,
               [&](const json& j, const std::string& ep) {
                 LS::Source s;
                 if (w.object(j, ep, {"id", "itemId", "output"})) {
                   s.id = w.idField(j, "id", ep);
                   s.itemId = w.idField(j, "itemId", ep);
                   s.output = w.idField(j, "output", ep);
                 }
                 m.sources.push_back(std::move(s));
               });
  w.arrayField(
      nodes, "splitter", p, 0, unbounded, [&](const json& j, const std::string& ep) {
        LS::Splitter s;
        if (w.object(j, ep, {"id", "input", "outputs", "outputPolicy"})) {
          s.id = w.idField(j, "id", ep);
          s.input = w.idField(j, "input", ep);
          s.outputs = w.idArrayField(j, "outputs", ep, true,
                                     LS::minSplitterOutputs,
                                     LS::maxSplitterOutputs, true);
          s.policy = w.enumField(j, "outputPolicy", ep, outputPolicies,
                                 LS::OutputPolicy::ShortestQueue);
        }
        m.splitters.push_back(std::move(s));
      });
  w.arrayField(
      nodes, "merger", p, 0, unbounded, [&](const json& j, const std::string& ep) {
        LS::Merger s;
        if (w.object(j, ep, {"id", "output", "inputs", "inputPolicy"})) {
          s.id = w.idField(j, "id", ep);
          s.output = w.idField(j, "output", ep);
          s.inputs = w.idArrayField(j, "inputs", ep, true, LS::minMergerInputs,
                                    LS::maxMergerInputs, true);
          s.policy = w.enumField(j, "inputPolicy", ep, inputPolicies,
                                 LS::InputPolicy::FirstBlocked);
        }
        m.mergers.push_back(std::move(s));
      });
  w.arrayField(
      nodes, "station", p, 0, LS::maxStations, [&](const json& j, const std::string& ep) {
        LS::Station s;
        if (w.object(j, ep, {"id", "output", "inputs", "inputPolicy", "ops"})) {
          s.id = w.idField(j, "id", ep);
          s.output = w.idField(j, "output", ep);
          s.inputs = w.idArrayField(j, "inputs", ep, true, 1,
                                    LS::maxStationInputs, true);
          s.policy = w.enumField(j, "inputPolicy", ep, inputPolicies,
                                 LS::InputPolicy::FirstBlocked);
          w.arrayField(j, "ops", ep, 1, LS::maxOpsPerStation,
                       [&](const json& o, const std::string& op) {
                         LS::StationOp so;
                         if (w.object(o, op, {"opId", "mean", "sd", "dist"})) {
                           so.opId = w.idField(o, "opId", op);
                           so.mean = static_cast<std::uint32_t>(
                               w.uintField(o, "mean", op, 1, LS::maxDuration)
                                   .value_or(1));
                           so.sd = static_cast<std::uint32_t>(
                               w.uintField(o, "sd", op, 0, LS::maxDuration)
                                   .value_or(0));
                           so.dist = w.enumField(o, "dist", op, dists,
                                                 LS::Dist::Normal);
                         }
                         s.ops.push_back(std::move(so));
                       });
        }
        m.stations.push_back(std::move(s));
      });
  w.arrayField(nodes, "sink", p, 1, unbounded,
               [&](const json& j, const std::string& ep) {
                 LS::Sink s;
                 if (w.object(j, ep, {"id", "inputs", "needs"})) {
                   s.id = w.idField(j, "id", ep);
                   s.inputs = w.idArrayField(j, "inputs", ep, true, 1,
                                             LS::maxSinkInputs, true);
                   s.needs = w.requirementField(j, "needs", ep);
                 }
                 m.sinks.push_back(std::move(s));
               });
  w.arrayField(
      nodes, "belt", p, 1, unbounded, [&](const json& j, const std::string& ep) {
        LS::Belt b;
        if (w.object(j, ep, {"id", "from", "to", "travelTime", "capacity"})) {
          b.id = w.idField(j, "id", ep);
          b.from = w.idField(j, "from", ep);
          b.to = w.idField(j, "to", ep);
          b.travelTime = static_cast<std::uint32_t>(
              w.uintField(j, "travelTime", ep, 1, LS::maxDuration).value_or(1));
          b.capacity = static_cast<std::uint8_t>(
              w.uintField(j, "capacity", ep, 1, LS::maxBeltCapacity)
                  .value_or(1));
        }
        m.belts.push_back(std::move(b));
      });

  std::size_t total{};
  bool allArrays{true};
  for (const auto* k : {"source", "splitter", "merger", "station", "sink", "belt"}) {
    const auto it{nodes.find(k)};
    if (it == nodes.end() || !it->is_array())
      allArrays = false;
    else
      total += it->size();
  }
  if (allArrays && total < LS::minComponents)
    w.add(IssueCode::TooFew, p,
          std::format("needs at least {} components", LS::minComponents));
  else if (total > LS::maxComponents)
    w.add(IssueCode::TooMany, p,
          std::format("at most {} components in total", LS::maxComponents));
}

void walkRun(Walker& w, const json& run, LS::Model& m) {
  const std::string p{"/run"};
  if (!w.object(run, p,
                {"seed", "replications", "horizon", "warmup", "confidence"}))
    return;
  m.run.seed = w.uintField(run, "seed", p, 0, LS::maxSeed).value_or(0);
  m.run.replications = static_cast<std::uint16_t>(
      w.uintField(run, "replications", p, 1, LS::maxReplications).value_or(1));
  m.run.horizon = static_cast<std::uint32_t>(
      w.uintField(run, "horizon", p, 1, LS::maxHorizon).value_or(1));
  m.run.warmup = static_cast<std::uint32_t>(
      w.uintField(run, "warmup", p, 0, LS::maxWarmup).value_or(0));
  if (const json* c{w.field(run, "confidence", p, true)}) {
    const std::string cp{p + "/confidence"};
    if (!c->is_number_integer()) {
      w.add(IssueCode::WrongType, cp, "expected an integer literal");
    } else {
      const bool ok{c->is_number_unsigned() &&
                    (c->get<std::uint64_t>() == 90 ||
                     c->get<std::uint64_t>() == 95 ||
                     c->get<std::uint64_t>() == 99)};
      if (ok)
        m.run.confidence = static_cast<std::uint8_t>(c->get<std::uint64_t>());
      else
        w.add(IssueCode::BadEnum, cp, "must be one of: 90, 95, 99");
    }
  }
}

void walkRoot(Walker& w, const json& root, LS::Model& m) {
  w.object(root, "",
           {"version", "items", "operations", "nodes", "run", "ui"});
  w.arrayField(root, "items", "", 1, LS::maxItems,
               [&](const json& j, const std::string& ep) {
                 LS::ItemDecl it;
                 if (w.object(j, ep, {"id", "tags"})) {
                   it.id = w.idField(j, "id", ep);
                   it.tags = w.idArrayField(j, "tags", ep, false, 0,
                                            LS::maxTagsPerItem, true);
                 }
                 m.items.push_back(std::move(it));
               });
  if (const json* ops{w.field(root, "operations", "", true)})
    walkOperations(w, *ops, m);
  if (const json* nodes{w.field(root, "nodes", "", true)})
    walkNodes(w, *nodes, m);
  if (const json* run{w.field(root, "run", "", true)})
    walkRun(w, *run, m);
  if (const json* ui{w.field(root, "ui", "", false)}; ui && !ui->is_object())
    w.add(IssueCode::WrongType, "/ui", "expected an object");
}

void writeWarnings(json& arr, std::span<const LS::Warning> warnings) {
  for (const auto& wn : warnings)
    arr.push_back(json{{"code", std::string{LS::codeName(wn.code)}},
                       {"path", wn.path},
                       {"message", wn.message}});
}

std::string dumpJson(const json& j) {
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

} // namespace

namespace Srv {

std::expected<LS::Model, ParseFailure> parseRequest(std::string_view body) {
  json doc;
  try {
    doc = json::parse(body);
  } catch (const json::parse_error& e) {
    ParseFailure f{.kind = JSONError::Malformed};
    f.diagnostics.add(IssueCode::MalformedJson, "", cleanMessage(e.what()),
                      locate(body, e.byte));
    return std::unexpected{std::move(f)};
  } catch (const json::exception& e) {
    // For example a number such as 1e999 (out_of_range, id 406).
    ParseFailure f{.kind = JSONError::Malformed};
    f.diagnostics.add(IssueCode::MalformedJson, "", cleanMessage(e.what()));
    return std::unexpected{std::move(f)};
  }

  ParseFailure f{.kind = JSONError::Invalid};
  Walker w{f.diagnostics};
  if (!doc.is_object()) {
    w.add(IssueCode::WrongType, "", "expected an object");
    return std::unexpected{std::move(f)};
  }

  // Version first: on any problem nothing else is checked.
  const auto v{doc.find("version")};
  if (v == doc.end()) {
    w.add(IssueCode::MissingKey, "/version", "missing required key 'version'");
    return std::unexpected{std::move(f)};
  }
  if (!v->is_number_integer()) {
    w.add(IssueCode::WrongType, "/version", "expected an integer literal");
    return std::unexpected{std::move(f)};
  }
  if (!v->is_number_unsigned() || v->get<std::uint64_t>() != LS::kSchemaVersion) {
    w.add(IssueCode::UnsupportedVersion, "/version",
          std::format("version must be {}", LS::kSchemaVersion));
    return std::unexpected{std::move(f)};
  }

  LS::Model m;
  walkRoot(w, doc, m);
  if (!f.diagnostics.empty())
    return std::unexpected{std::move(f)};
  return m;
}

std::string errorBody(const ParseFailure& failure) {
  json body;
  body["error"] = failure.kind == JSONError::Malformed ? "malformed_json"
                                                       : "invalid_document";
  if (failure.diagnostics.truncated)
    body["truncated"] = true;
  auto& arr{body["issues"] = json::array()};
  for (const auto& i : failure.diagnostics.issues) {
    json o{{"code", std::string{LS::codeName(i.code)}},
           {"path", i.path},
           {"message", i.message}};
    if (i.pos) {
      o["line"] = i.pos->line;
      o["column"] = i.pos->column;
      o["offset"] = i.pos->offset;
    }
    arr.push_back(std::move(o));
  }
  return dumpJson(body);
}

std::string simpleErrorBody(std::string_view code, std::string_view message) {
  json body{{"error", std::string{code}}};
  if (!message.empty())
    body["message"] = std::string{message};
  return dumpJson(body);
}

std::string acceptedBody(std::span<const LS::Warning> warnings) {
  json body{{"state", "running"}, {"warnings", json::array()}};
  writeWarnings(body["warnings"], warnings);
  return dumpJson(body);
}

} // namespace Srv
