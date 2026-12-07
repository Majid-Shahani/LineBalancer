/// @file diagnostics.cpp
/// @brief Implementation of `LineSimulator:diagnostics`.
module LineSimulator;

import std;

namespace LS {

namespace {

constexpr std::array<std::string_view, issueCodeCount> issueNames{
    "malformed_json",
    "unsupported_version",
    "unknown_key",
    "missing_key",
    "wrong_type",
    "out_of_range",
    "bad_id",
    "bad_enum",
    "too_few",
    "too_many",
    "duplicate_entry",
    "duplicate_id",
    "unknown_reference",
    "wrong_kind_reference",
    "belt_self_loop",
    "belt_claimed_twice",
    "belt_not_listed_by_producer",
    "belt_not_listed_by_consumer",
    "belt_endpoint_mismatch",
    "graph_cycle",
    "unknown_item",
    "unknown_tag",
    "unknown_operation",
    "transform_same_type",
    "sink_mismatch",
    "recipe_type_mismatch",
    "recipe_unsatisfiable",
    "too_many_slots",
    "too_many_states",
    "unroutable_state",
    "slot_unsatisfiable",
    "sink_unreachable",
    "warmup_too_long",
};

constexpr std::array<std::string_view, warningCodeCount> warningNames{
    "mean_shift",
    "high_cv_normal",
};

constexpr auto allIssues{[] {
  std::array<IssueCode, issueCodeCount> a{};
  for (std::size_t i{}; i < a.size(); ++i)
    a[i] = static_cast<IssueCode>(i);
  return a;
}()};

constexpr std::array<WarningCode, warningCodeCount> allWarnings{
    WarningCode::MeanShift, WarningCode::HighCvNormal};

} // namespace

std::string_view codeName(IssueCode c) noexcept {
  return issueNames[static_cast<std::size_t>(c)];
}

std::string_view codeName(WarningCode c) noexcept {
  return warningNames[static_cast<std::size_t>(c)];
}

std::span<const IssueCode> allIssueCodes() noexcept { return allIssues; }

std::span<const WarningCode> allWarningCodes() noexcept { return allWarnings; }

void Diagnostics::add(IssueCode code, std::string path, std::string message,
                      std::optional<ErrorPos> pos) {
  if (issues.size() >= maxIssues) {
    truncated = true;
    return;
  }
  issues.push_back({.code = code,
                    .path = std::move(path),
                    .message = std::move(message),
                    .pos = pos});
}

} // namespace LS
