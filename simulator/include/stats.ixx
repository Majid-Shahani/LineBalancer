/// @file stats.ixx
/// @brief Partition `LineSimulator:stats`: per-replication metrics, scalar
///        and exact series accumulators, Student t values, MSER and the
///        aggregate over replications.
/// @see Specs §10
export module LineSimulator:stats;

import std;
import :compile;
import :engine;

export namespace LS {

/// Precision threshold of the replication hint (Specs §10.4).
inline constexpr double relHalfWidthHint{0.05};

/// Line metrics, in order (Specs §10.2).
enum class LineMetric : std::uint8_t { Finished, Throughput, Wip, LeadTicks, LeadMaxTicks };
inline constexpr std::uint32_t lineMetricCount{5};

/// Station metrics before the per-slot pairs (Specs §10.2).
enum class StationMetric : std::uint8_t {
  Utilization, Blocked, Starved, JobRate, MeanJobTicks, ActivePeriodTicks
};
inline constexpr std::uint32_t stationMetricCount{6};

/// Belt metrics, in order (Specs §10.2).
enum class BeltMetric : std::uint8_t {
  Occupancy, Available, Full, Empty, Backlog, TransitLimited, Limit, Flow,
  Saturation, SojournTicks, ActivePeriodTicks
};
inline constexpr std::uint32_t beltMetricCount{11};

/// Series quantities per entity (Specs §10.6), in order.
inline constexpr std::uint32_t lineSeriesCount{2};    ///< completed, wipInt
inline constexpr std::uint32_t stationSeriesCount{5}; ///< working, blocked, starved, jobsDone, periods
inline constexpr std::uint32_t beltSeriesCount{7};    ///< occInt, full, limit, backlog, transit, taken, periods

/// Position of every entity's first metric in the metric vector.
struct MetricLayout {
  std::uint32_t count{};                 ///< M
  std::vector<std::uint32_t> source;     ///< per source (engine order)
  std::vector<std::uint32_t> splitter;   ///< per splitter: one share per output
  std::vector<std::uint32_t> merger;     ///< per merger: one share per input
  std::vector<std::uint32_t> station;    ///< per station: 6 + 2 x slots
  std::vector<std::uint32_t> sink;       ///< per sink
  std::vector<std::uint32_t> belt;       ///< per belt: 11

  /// Index of a line metric.
  [[nodiscard]] static constexpr std::uint32_t line(LineMetric m) noexcept {
    return static_cast<std::uint32_t>(m);
  }
  /// Index of a station metric.
  [[nodiscard]] std::uint32_t at(std::uint16_t station, StationMetric m) const noexcept {
    return this->station[station] + static_cast<std::uint32_t>(m);
  }
  /// Index of `starvedExclusive[k]` (`any = false`) or `starvedAny[k]`.
  [[nodiscard]] std::uint32_t slot(std::uint16_t station, std::uint8_t k, bool any) const noexcept {
    return this->station[station] + stationMetricCount + 2u * k + (any ? 1u : 0u);
  }
  /// Index of a belt metric.
  [[nodiscard]] std::uint32_t at(std::uint16_t belt, BeltMetric m) const noexcept {
    return this->belt[belt] + static_cast<std::uint32_t>(m);
  }
};

/// @brief Build the metric layout of a compiled line.
/// @param[in] compiled engine tables
/// @return the layout; `count` equals `MemoryEstimate::metricCount`
/// @note O(components), reentrant. @see Specs §10.2
[[nodiscard]] MetricLayout makeMetricLayout(const Compiled& compiled);

/// @brief Derive the metric vector of one replication.
/// @param[in] compiled engine tables
/// @param[in] layout the metric layout
/// @param[in] result a non-deadlocked replication
/// @return M doubles; undefined metrics are NaN
/// @note O(M), reentrant. @see Specs §10.2
[[nodiscard]] std::vector<double> deriveMetrics(const Compiled& compiled,
                                                const MetricLayout& layout,
                                                const RunResult& result);

/// One replication reduced for folding (Specs §10.1).
struct Folded {
  std::uint16_t replication{};          ///< index
  std::optional<DeadlockInfo> deadlock; ///< present for a deadlocked replication
  bool integrityOk{true};               ///< both residuals are 0
  std::uint64_t finished{};             ///< units completed in the window
  std::vector<double> metrics;          ///< empty for a deadlocked replication
};

/// @brief Reduce a `RunResult` to a `Folded` record.
/// @param[in] compiled engine tables
/// @param[in] layout the metric layout
/// @param[in] result the replication
/// @return the record
/// @note O(M), reentrant. @see Specs §10.1
[[nodiscard]] Folded reduce(const Compiled& compiled, const MetricLayout& layout,
                            const RunResult& result);

/// Welford accumulator of one metric (Specs §10.3).
struct Welford {
  std::uint64_t count{}; ///< values added
  double mean{};         ///< running mean
  double m2{};           ///< sum of squared deviations

  /// @brief Add a value; NaN is skipped.
  void add(double x) noexcept {
    if (std::isnan(x))
      return;
    ++count;
    const double delta{x - mean};
    mean += delta / static_cast<double>(count);
    m2 += delta * (x - mean);
  }
  /// @brief Sample standard deviation (count >= 2), else 0.
  [[nodiscard]] double sd() const noexcept {
    return count >= 2 ? std::sqrt(m2 / static_cast<double>(count - 1)) : 0.0;
  }
};

/// @brief Two-sided Student t critical value.
/// @param[in] df degrees of freedom, >= 1
/// @param[in] confidenceIndex 0 = 90%, 1 = 95%, 2 = 99%
/// @return t, interpolated linearly in 1/df between grid points
/// @note O(1), reentrant. @see Specs §10.5
[[nodiscard]] double tValue(std::uint64_t df, std::uint8_t confidenceIndex) noexcept;

/// @brief MSER truncation point of a series.
/// @param[in] y the series (one value per batch)
/// @return d in 0..n/2 minimising MSER(d); ties take the smallest d
/// @note O(n), reentrant. @see Specs §10.7
[[nodiscard]] std::uint16_t mserTruncation(std::span<const double> y) noexcept;

/// Exact integer accumulators of the series cells (Specs §10.6).
class SeriesAccumulator {
public:
  SeriesAccumulator() = default;
  /// @brief Size for a compiled line.
  SeriesAccumulator(const Compiled& compiled, const RunConfig& run);
  /// @brief Add the per-bucket values of one non-deadlocked replication.
  /// @note O(Q x buckets); integer sums, so the order of calls is irrelevant.
  void add(const RunResult& result);
  /// @brief Quantities per bucket: Q = 2 + 5 x stations + 7 x belts.
  [[nodiscard]] std::uint32_t quantities() const noexcept { return q_; }
  /// @brief Buckets.
  [[nodiscard]] std::uint32_t buckets() const noexcept { return buckets_; }
  /// @brief Replications added.
  [[nodiscard]] std::uint64_t count() const noexcept { return n_; }
  /// @brief Mean of cell (quantity, bucket).
  [[nodiscard]] double mean(std::uint32_t quantity, std::uint32_t bucket) const noexcept;
  /// @brief Sample sd of a cell from the exact integer sums (0 when n < 2).
  [[nodiscard]] double sd(std::uint32_t quantity, std::uint32_t bucket) const noexcept;
  /// @brief Raw sums, for order-independence checks.
  [[nodiscard]] const std::vector<std::uint64_t>& sums() const noexcept { return sum_; }
  /// @brief Raw squared sums (low and high words interleaved).
  [[nodiscard]] const std::vector<std::uint64_t>& squares() const noexcept { return sq_; }

private:
  std::uint32_t q_{};
  std::uint32_t buckets_{};
  std::uint16_t stations_{};
  std::uint16_t belts_{};
  std::uint64_t n_{};
  std::vector<std::uint64_t> sum_; ///< q x buckets
  std::vector<std::uint64_t> sq_;  ///< 2 x q x buckets (lo, hi)
};

/// Summary of one metric over the used replications.
struct MetricStat {
  std::uint64_t count{}; ///< replications that contributed
  double mean{std::numeric_limits<double>::quiet_NaN()}; ///< NaN when count = 0
  double sd{};   ///< valid when count >= 2
  double half{}; ///< confidence half-width, valid when count >= 2
};

/// Everything the report and diagnosis need (Specs §10.8).
struct Aggregate {
  RunConfig run;                       ///< echo of the run settings
  std::uint16_t replications{};        ///< replications run
  std::uint16_t nUsed{};               ///< without deadlock
  std::uint16_t deadlocked{};          ///< with deadlock
  MetricLayout layout;                 ///< metric positions
  std::vector<MetricStat> metrics;     ///< per metric
  SeriesAccumulator series;            ///< per cell
  std::vector<std::uint32_t> bucketTicks; ///< length of each bucket
  /// Ranking matrix: replications x K (stations then belts, engine order),
  /// `activePeriodTicks`; NaN for deadlocked replications.
  std::vector<double> ranking;
  std::vector<std::optional<std::uint64_t>> finishedPerReplication; ///< null if deadlocked
  std::uint64_t finishedMin{};         ///< over used replications
  std::uint64_t finishedMax{};         ///< over used replications
  double relHalfWidth{};               ///< half / mean of `finished`
  bool moreReplications{};             ///< relHalfWidth above the hint
  std::uint32_t suggestedReplications{}; ///< Law's approximation
  std::uint32_t suggestedWarmupTicks{}; ///< MSER
  bool warmupTooShort{};               ///< suggested > warm-up
  bool horizonTooShort{};              ///< MSER hit its upper bound
  std::vector<std::pair<std::uint16_t, DeadlockInfo>> deadlocks; ///< ascending
  bool integrityOk{true};              ///< every used replication passed
  std::optional<std::uint16_t> firstBadReplication; ///< when not ok

  /// @brief Number of ranked components: stations + belts.
  [[nodiscard]] std::size_t rankedCount() const noexcept {
    return layout.station.size() + layout.belt.size();
  }
};

/// Folds `Folded` records in replication-index order into an `Aggregate`.
class AggregateBuilder {
public:
  /// @brief Start an aggregate for a compilation.
  AggregateBuilder(const Compiled& compiled, const RunConfig& run);
  /// @brief Fold the next record; records must arrive in index order.
  void fold(const Folded& record);
  /// @brief Add the series of a non-deadlocked replication (any order).
  void addSeries(const RunResult& result) { agg_.series.add(result); }
  /// @brief Finalise intervals, hints and the warm-up check.
  /// @return the aggregate
  [[nodiscard]] Aggregate finish() &&;

private:
  const Compiled* compiled_;
  Aggregate agg_;
  std::vector<Welford> acc_;
  Welford finished_;
};

} // namespace LS
