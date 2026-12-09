/// @file diagnosis.ixx
/// @brief Partition `LineSimulator:diagnosis`: the bottleneck rating by mean
///        active period, joint bottlenecks, findings, traces and the
///        time-resolved bottleneck.
/// @see Specs §11
export module LineSimulator:diagnosis;

import std;
import :compile;
import :stats;

export namespace LS {

/// Tunable thresholds (Specs §11.4).
inline constexpr double thetaUtil{0.90};      ///< StationCapacity
inline constexpr double thetaFull{0.50};      ///< StationCapacity, MergeUnfair
inline constexpr double thetaStarve{0.20};    ///< UpstreamLimiting, BeltLimit, traces
inline constexpr double thetaBlock{0.20};     ///< DownstreamBlocked, traces
inline constexpr double thetaLimit{0.10};     ///< BeltLimit, traces
inline constexpr double thetaSat{0.90};       ///< BeltLimit
inline constexpr double thetaImbalance{0.25}; ///< UnevenParallel
inline constexpr double thetaShare{0.80};     ///< MergeUnfair
inline constexpr double thetaMin{0.01};       ///< ranking cut-off

/// Finding codes, in report order (Specs §11.5).
enum class FindingCode : std::uint8_t {
  StationCapacity,    ///< station_capacity
  UpstreamLimiting,   ///< upstream_limiting
  DownstreamBlocked,  ///< downstream_blocked
  BeltLimit,          ///< belt_limit
  UnevenParallel,     ///< uneven_parallel
  MergeUnfair,        ///< merge_unfair
  ShiftingBottleneck, ///< shifting_bottleneck
};

/// @brief JSON spelling of a finding code.
[[nodiscard]] std::string_view codeName(FindingCode c) noexcept;

/// One named number, a list of (component, number) pairs, or (component, metric) pairs.
struct Evidence {
  std::string name;                                 ///< for example `utilization`
  double value{};                                   ///< used when both lists are empty
  std::vector<std::pair<Ref, double>> list;         ///< per component scalar values
  std::vector<std::pair<Ref, MetricStat>> metrics;  ///< per component metric objects
};

/// One rule-based finding.
struct Finding {
  FindingCode code{};                  ///< rule
  Ref subject;                         ///< component, or {0, noIndex} for the line
  std::optional<std::uint8_t> slot;    ///< station slot, when relevant
  std::vector<Evidence> evidence;      ///< named numbers
  std::vector<Ref> trace;              ///< last element is the blame target
  std::optional<std::uint32_t> hintCapacity; ///< BeltLimit only
};

/// One entry of the ranking.
struct RankEntry {
  Ref ref;                 ///< station or belt
  std::uint32_t rank{};    ///< 1-based
  MetricStat activePeriod; ///< ticks, over used replications
  double activeShare{};    ///< utilization or transitLimited
  bool joint{};            ///< statistically not distinguishable from the top
};

/// Result of `diagnose` (Specs §11.8).
struct Diagnosis {
  std::vector<RankEntry> ranking;               ///< components above thetaMin
  std::optional<Ref> top;                       ///< the bottleneck
  std::vector<Ref> joint;                       ///< joint bottleneck set
  std::vector<Finding> findings;                ///< ordered by code, subject, slot
  std::vector<std::optional<Ref>> dominant;     ///< per bucket
  std::vector<double> dominantValue;            ///< per bucket, ticks
  double shiftIndex{};                          ///< share of measured buckets not led by the top
};

/// @brief Rate bottlenecks and derive findings from an aggregate.
/// @param[in] aggregate statistics over the used replications
/// @param[in] compiled engine tables
/// @param[in] names model order for tie-breaks
/// @return the diagnosis; empty when no replication was used
/// @note O(K x replications + findings), reentrant. @see Specs §11
[[nodiscard]] Diagnosis diagnose(const Aggregate& aggregate, const Compiled& compiled,
                                 const Names& names);

} // namespace LS
