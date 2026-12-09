/// @file engine.ixx
/// @brief Partition `LineSimulator:engine`: run state, the instant loop, the
///        node kernels and deadlock detection.
/// @see Specs §5, §6, §7
export module LineSimulator:engine;

import std;
import :model;
import :compile;
import :rng;

export namespace LS {

/// Errors of `createRunState`.
enum class EngineError : std::uint8_t {
  OutOfMemory, ///< the heap block could not be allocated
};

/// Errors of `runReplication`.
enum class RunError : std::uint8_t {
  Cancelled, ///< the cancel flag was set
};

/// Timer implementation used by the instant loop (Specs §6.4, §6.8).
enum class TimerVariant : std::uint8_t {
  Auto,  ///< Array below `heapTimerThreshold`, Heap at or above it
  Array, ///< Variant A: array minimum scan
  Heap,  ///< Variant B: binary min-heap of (time, index) pairs
};

/// Node-count threshold above which `TimerVariant::Auto` selects the binary heap (Specs §6.8).
inline constexpr std::uint16_t heapTimerThreshold{64};

/// Cancellation and progress hooks of one replication.
struct RunControl {
  const std::atomic<bool>* cancel{};  ///< read every 4096 instants, may be null
  std::atomic<std::uint32_t>* progress{}; ///< receives `now`, may be null
};

/// Number of instants between two polls of `RunControl`.
inline constexpr std::uint64_t pollInstants{4096};

/// State code names (Specs §5.4).
inline constexpr std::uint8_t codeWorking{0};      ///< WORKING
inline constexpr std::uint8_t codeBlocked{1};      ///< BLOCKED
inline constexpr std::uint8_t codeStarved0{2};     ///< STARVED_0 (2..9 = slot k)
inline constexpr std::uint8_t codeStarvedMulti{10}; ///< STARVED_MULTI
inline constexpr std::uint8_t codeReady{11};       ///< READY
/// Vertex state of a splitter, merger or source waiting for room downstream.
inline constexpr std::uint8_t waitingForRoom{16};
/// Vertex state of a splitter or merger waiting for supply upstream.
inline constexpr std::uint8_t waitingForSupply{17};

/// One node of a deadlock, with its state at the stop.
struct WaitVertex {
  Ref node;          ///< kind and engine index
  std::uint8_t state{}; ///< station state code, or waitingForRoom / waitingForSupply
  friend bool operator==(const WaitVertex&, const WaitVertex&) = default;
};

/// What a deadlocked replication records (Specs §6.6).
struct DeadlockInfo {
  std::uint32_t at{};             ///< ticks, `deadlockAt`
  std::vector<WaitVertex> stuck;  ///< stuck set, in drain order
  std::vector<WaitVertex> path;   ///< the wait-for cycle, or the chain
  bool cycle{};                   ///< true when `path` is a cycle
  friend bool operator==(const DeadlockInfo&, const DeadlockInfo&) = default;
};

/// Result of one replication (Specs §5.9). Window values unless stated.
struct RunResult {
  std::uint16_t replication{};        ///< index
  std::uint64_t repSeed{};            ///< replication seed
  std::uint32_t endTime{};            ///< horizon, or the deadlock stop time
  std::optional<DeadlockInfo> deadlock; ///< present for a deadlocked replication
  std::uint32_t windowTicks{};        ///< measured window
  std::uint64_t finished{};           ///< units completed in the window
  std::uint64_t events{};             ///< whole run: timer entries fired
  std::uint64_t instants{};           ///< whole run: clock values visited
  std::uint64_t wipInt{};             ///< unit-ticks of WIP in the window
  std::uint64_t leadSum{};            ///< ticks, sum of lead times
  std::uint32_t leadMax{};            ///< ticks, largest lead time
  std::vector<std::uint64_t> srcCreated;    ///< per source (engine order)
  std::vector<std::uint64_t> sinkCompleted; ///< per sink (engine order)
  std::vector<StationStats> stations; ///< per station, control fields zero
  std::vector<BeltStats> belts;       ///< per belt, control fields zero
  std::vector<std::array<std::uint64_t, 16>> routed; ///< per splitter output
  std::uint16_t seriesRows{};         ///< rows written
  /// Whole-run cumulative rows: time, completed, wipInt; per station working,
  /// blocked, starved, jobsDone, periods; per belt occInt, taken, fullTicks,
  /// limitTicks, backlogTicks, transitTicks, periods.
  std::vector<std::uint64_t> series;
  std::int64_t conservationResidual{}; ///< 0 when units are conserved
  std::vector<std::int64_t> littleResidual; ///< per belt, 0 (Little's identity)
  friend bool operator==(const RunResult&, const RunResult&) = default;

  /// @brief Number of values per series row: 3 + 5 x stations + 7 x belts.
  [[nodiscard]] std::size_t seriesWidth() const noexcept {
    return 3 + 5 * stations.size() + 7 * belts.size();
  }
};

/// The mutable state of one replication: one 64-byte-aligned block, either
/// in a caller's stack buffer or on the heap (Specs §5.1).
class RunState {
public:
  RunState() = default;
  RunState(const RunState&) = delete;
  RunState& operator=(const RunState&) = delete;
  RunState(RunState&& o) noexcept { swap(o); }
  RunState& operator=(RunState&& o) noexcept {
    RunState tmp{std::move(o)};
    swap(tmp);
    return *this;
  }
  ~RunState();

  /// @brief True when the block lives on the heap.
  [[nodiscard]] bool onHeap() const noexcept { return heap_; }
  /// @brief The raw block (for byte-identity checks).
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return {data_, size_};
  }
  /// @brief Mutable start of the block.
  [[nodiscard]] std::byte* data() noexcept { return data_; }

private:
  friend std::expected<RunState, EngineError>
  createRunState(const Compiled& compiled, std::span<std::byte> stackBuffer,
                 bool forceHeap);
  void swap(RunState& o) noexcept {
    std::swap(data_, o.data_);
    std::swap(size_, o.size_);
    std::swap(heap_, o.heap_);
  }
  std::byte* data_{};
  std::uint32_t size_{};
  bool heap_{};
};

/// @brief Create the run state of one worker.
/// @details Places the block in `stackBuffer` when it fits (at most
///          `stackStateMax` bytes and 64-byte aligned), otherwise on the heap.
///          Placement never changes a result.
/// @param[in] compiled engine tables
/// @param[in] stackBuffer the worker's stack buffer, may be empty
/// @param[in] forceHeap place on the heap even when the buffer fits (tests)
/// @return the run state, or `OutOfMemory`
/// @note O(1) plus the allocation; called once per worker. @see Specs §5.1
[[nodiscard]] std::expected<RunState, EngineError>
createRunState(const Compiled& compiled, std::span<std::byte> stackBuffer,
               bool forceHeap = false);

/// @brief Zero-fill the block and write the initial state of a replication.
/// @param[in,out] state the run state
/// @param[in] compiled engine tables
/// @param[in] run run settings
/// @param[in] replication 0-based index
/// @post byte-identical to any other reset with the same arguments
/// @note O(size of the block), no allocation. @see Specs §5.1, §6.2
void reset(RunState& state, const Compiled& compiled, const RunConfig& run,
           std::uint16_t replication);

/// @brief Run one replication to the horizon or a deadlock.
/// @param[in] compiled engine tables
/// @param[in] run run settings
/// @param[in,out] state a run state created for `compiled`
/// @param[in] replication 0-based index
/// @param[in] control cancellation and progress hooks
/// @param[in] timerVariant timer implementation (results are byte-identical)
/// @return the `RunResult`, or `Cancelled`
/// @note reentrant; one thread uses a `RunState` at a time. A deadlock is a
///       result, not an error. @see Specs §6
[[nodiscard]] std::expected<RunResult, RunError>
runReplication(const Compiled& compiled, const RunConfig& run, RunState& state,
               std::uint16_t replication, RunControl control = {},
               TimerVariant timerVariant = TimerVariant::Auto);

} // namespace LS
