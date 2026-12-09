/// @file report.ixx
/// @brief Partition `LineSimulator:report`: the `Report` value, in model
///        order with ids, built once per completed job.
/// @see Specs §12
export module LineSimulator:report;

import std;
import :model;
import :diagnostics;
import :compile;
import :engine;
import :stats;
import :diagnosis;

export namespace LS {

/// Largest number of ranking entries in a summary report (Specs §12.3).
inline constexpr std::size_t summaryRankingMax{20};
/// Deadlocked replications reported in full (Specs §12.6).
inline constexpr std::size_t deadlockDetailsMax{16};

/// JSON spelling of a component kind (`NodeKind` value or `beltKind`).
[[nodiscard]] std::string_view kindName(std::uint8_t kind) noexcept;
/// JSON spelling of a station state code or a waiting vertex state.
[[nodiscard]] std::string stateName(std::uint8_t state);
/// JSON spellings of the policies.
[[nodiscard]] std::string_view policyName(OutputPolicy p) noexcept;
[[nodiscard]] std::string_view policyName(InputPolicy p) noexcept;

/// A component as the report names it.
struct KindId {
  std::string_view kind; ///< `station`, `belt`, ...
  std::string id;        ///< model id
  friend bool operator==(const KindId&, const KindId&) = default;
};

/// A stuck node of a deadlock.
struct StuckVertex {
  KindId node;       ///< component
  std::string state; ///< state name
};

/// One deadlocked replication in full (Specs §12.6).
struct DeadlockDetail {
  std::uint16_t replication{};   ///< index
  std::uint32_t deadlockAt{};    ///< ticks
  std::vector<StuckVertex> stuck; ///< stuck set
  std::vector<StuckVertex> path;  ///< cycle or chain
  bool cycle{};                  ///< `cycle` when true, else `chain`
};

/// `line` block.
struct LineBlock {
  MetricStat finished, throughput, wip, leadTicks, leadMaxTicks;
  std::uint64_t finishedMin{}, finishedMax{};
  double relHalfWidth{};
};

/// One ranking row.
struct RankRow {
  std::uint32_t rank{};
  KindId component;
  MetricStat activePeriodTicks;
  double activeShare{};
  bool joint{};
};

struct SourceRow { std::string id; MetricStat rate; };
struct SinkRow { std::string id; MetricStat rate; };
struct SplitterRow {
  std::string id;
  std::string_view policy;
  std::vector<std::string> outputs;
  std::vector<MetricStat> share;
};
struct MergerRow {
  std::string id;
  std::string_view policy;
  std::vector<std::string> inputs;
  std::string output;
  std::vector<MetricStat> share;
};
struct SlotRow {
  std::string itemId;
  std::vector<std::string> tags;
  std::vector<std::string> candidates;
};
struct StationRow {
  std::string id;
  std::uint16_t level{};
  std::vector<std::string> inputs;
  std::string output;
  std::vector<SlotRow> slots;
  MetricStat utilization, blocked, starved;
  std::vector<MetricStat> starvedExclusive, starvedAny;
  MetricStat jobRate, meanJobTicks;
  double nominalJobTicks{};
  MetricStat activePeriodTicks;
};
struct BeltRow {
  std::string id, from, to;
  std::uint32_t capacity{}, travelTicks{};
  MetricStat occupancy, fillRatio, available, full, empty, backlog, transitLimited, limit,
      flow, saturation, sojournTicks, activePeriodTicks;
};

/// One evidence entry with ids resolved.
struct EvidenceRow {
  std::string name;
  double value{};
  std::vector<std::pair<std::string, double>> list; ///< (id, value); used when isList
  std::vector<std::pair<KindId, MetricStat>> metrics; ///< (component, metric); used when isMetricList
  bool isList{};
  bool isMetricList{};
};
struct FindingRow {
  std::string_view code;
  std::optional<KindId> subject; ///< empty for the line
  std::optional<std::uint8_t> slot;
  std::vector<EvidenceRow> evidence;
  std::vector<KindId> trace;
  std::optional<std::uint32_t> hintCapacity;
};
struct DiagnosisBlock {
  std::optional<KindId> top;
  std::vector<KindId> joint;
  std::vector<FindingRow> findings;
  std::vector<std::optional<KindId>> dominant; ///< per bucket
  std::vector<double> dominantValue;
  double shiftIndex{};
};

/// One heatmap: `data[layer][row][bucket]`, flattened (Specs §12.5).
struct Heatmap {
  std::string name;                ///< H1 .. H6
  std::vector<std::string> layers; ///< H1 only
  std::vector<KindId> rows;        ///< model order, blocks by kind
  std::vector<double> data;        ///< layers x rows x buckets
  std::vector<double> sd;          ///< same shape
  double max{};                    ///< H5, H6: the largest cell
};
struct SeriesBlock {
  std::vector<std::uint32_t> bucketEndTicks;
  std::vector<Heatmap> matrices;
};

/// The report of a completed job (Specs §12.3, §12.4). Arrays in model order.
struct Report {
  bool deadlock{};                ///< `status` is `deadlock`
  RunConfig run;                  ///< settings
  std::uint16_t used{}, deadlocked{};
  std::vector<std::uint32_t> bucketTicks;
  std::vector<Warning> warnings;
  std::vector<std::uint16_t> deadlockReplications; ///< ascending
  std::vector<DeadlockDetail> deadlockDetails;     ///< first 16
  bool integrityOk{true};
  std::optional<std::uint16_t> firstBadReplication;
  bool moreReplications{};
  std::uint32_t suggestedReplications{};
  bool warmupTooShort{}, horizonTooShort{};
  std::uint32_t suggestedWarmupTicks{};
  bool stats{};                   ///< false when no replication was used
  LineBlock line;
  std::vector<RankRow> ranking;
  std::vector<SourceRow> sources;
  std::vector<SplitterRow> splitters;
  std::vector<MergerRow> mergers;
  std::vector<StationRow> stations;
  std::vector<SinkRow> sinks;
  std::vector<BeltRow> belts;
  DiagnosisBlock diagnosis;
  SeriesBlock series;
  std::vector<std::optional<std::uint64_t>> finished; ///< per replication
};

/// @brief Build the report of a completed job.
/// @param[in] aggregate statistics
/// @param[in] diagnosis result of `diagnose`
/// @param[in] compiled engine tables
/// @param[in] names ids and model order
/// @param[in] warnings compile warnings
/// @return the report
/// @note O(size of the full report), reentrant. @see Specs §12.8
[[nodiscard]] Report buildReport(const Aggregate& aggregate, const Diagnosis& diagnosis,
                                 const Compiled& compiled, const Names& names,
                                 std::span<const Warning> warnings);

} // namespace LS
