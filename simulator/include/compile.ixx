/// @file compile.ixx
/// @brief Partition `LineSimulator:compile`: semantic validation of a `Model`
///        and its compilation into immutable engine tables.
/// @see Specs §4
export module LineSimulator:compile;

import std;
import :model;
import :diagnostics;
import :rng;

export namespace LS {

/// "None" value of every u16 index.
inline constexpr std::uint16_t noIndex{0xFFFF};
/// "None" value of a slot index.
inline constexpr std::uint8_t noSlot{0xFF};
/// Time sentinel.
inline constexpr std::uint32_t timeInf{std::numeric_limits<std::uint32_t>::max()};
/// The empty item word.
inline constexpr std::uint64_t emptyItem{~std::uint64_t{0}};

// Every stored time stays below INF (Specs §4.8).
static_assert(std::uint64_t{maxHorizon} + 32ull * maxDuration <
              std::uint64_t{timeInf});

/// Node kinds (Specs §4.1).
enum class NodeKind : std::uint8_t {
  Source = 0,   ///< source
  Splitter = 1, ///< splitter
  Merger = 2,   ///< merger
  Station = 3,  ///< station
  Sink = 4,     ///< sink
};

/// A component reference: a node kind or a belt, with its engine index.
struct Ref {
  std::uint8_t kind{}; ///< `NodeKind` value, or `beltKind` for a belt
  std::uint16_t index{noIndex}; ///< engine index
  friend bool operator==(const Ref&, const Ref&) = default;
};

/// `Ref::kind` value of a belt.
inline constexpr std::uint8_t beltKind{5};

/// Run settings in engine form (Specs §4.9).
struct RunConfig {
  std::uint64_t seed{};              ///< master seed
  std::uint16_t replications{1};     ///< replications
  std::uint32_t horizon{1};          ///< ticks
  std::uint32_t warmupTicks{};       ///< ticks
  std::uint32_t windowTicks{1};      ///< horizon - warmupTicks, > 0
  std::uint32_t bucketWidth{1};      ///< ticks per series bucket
  std::uint16_t bucketCount{1};      ///< 1..256
  std::uint16_t firstMeasuredBucket{}; ///< first bucket inside the window
  std::uint8_t confidenceIndex{1};   ///< 0 = 90, 1 = 95, 2 = 99
  std::uint8_t confidence{95};       ///< 90, 95 or 99

  /// @brief End of bucket j (exclusive), in ticks.
  [[nodiscard]] std::uint32_t bucketEnd(std::uint32_t j) const noexcept {
    const std::uint64_t e{(std::uint64_t{j} + 1) * bucketWidth};
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(e, horizon));
  }
};

/// Memory needed by one job (Specs §9.6), in bytes.
struct MemoryEstimate {
  std::uint64_t runStateBytes{};  ///< exact size of one `RunState`
  std::uint64_t foldedBytes{};    ///< one `Folded` record
  std::uint64_t seriesAccBytes{}; ///< series accumulators
  std::uint64_t rankingBytes{};   ///< ranking matrix
  std::uint64_t reportBytes{};    ///< upper bound of the full report JSON
  std::uint64_t metricCount{};    ///< M, metrics per replication
};

/// Accounting record of one belt (Specs §5.6), 72 bytes.
struct BeltStats {
  std::uint64_t occInt;      ///< unit-ticks of occupancy
  std::uint64_t waitInt;     ///< unit-ticks of available units
  std::uint64_t entered;     ///< units pushed
  std::uint64_t taken;       ///< units taken
  std::uint64_t sojourn;     ///< ticks, sum over taken units
  std::uint32_t fullTicks;   ///< ticks at capacity
  std::uint32_t emptyTicks;  ///< ticks empty
  std::uint32_t backlogTicks; ///< ticks with an available unit
  std::uint32_t transitTicks; ///< ticks full with nothing available (active)
  std::uint32_t limitTicks;  ///< transit ticks while the consumer starved
  std::uint32_t periods;     ///< ended active periods
  std::uint32_t since;       ///< control: last flush time
  std::uint8_t active;       ///< control: active in the last interval
  std::uint8_t pad[3];       ///< zero
  friend bool operator==(const BeltStats&, const BeltStats&) = default;
};
static_assert(sizeof(BeltStats) == 72);

/// Accounting record of one station (Specs §5.6), 128 bytes.
struct StationStats {
  std::uint32_t codeTicks[16];       ///< ticks per state code
  std::uint32_t starvedSlotTicks[8]; ///< ticks with slot k missing
  std::uint64_t jobsStarted;         ///< jobs started
  std::uint64_t jobsDone;            ///< jobs finished
  std::uint32_t periods;             ///< ended active periods
  std::uint32_t since;               ///< control: last flush time
  std::uint8_t code;                 ///< control: current state code
  std::uint8_t active;               ///< control: active in the last interval
  std::uint8_t pad[6];               ///< zero
  friend bool operator==(const StationStats&, const StationStats&) = default;
};
static_assert(sizeof(StationStats) == 128);

/// Scalar control state of a run (Specs §5.2), 128 bytes.
struct ControlBlock {
  std::uint32_t now;        ///< clock
  std::uint32_t nextBucket; ///< next series sample time
  std::uint32_t warmAt;     ///< warm-up snapshot time, INF once taken
  std::uint32_t deadlockAt; ///< INF, or time a stuck set was found
  std::uint32_t wipSince;   ///< time of the last WIP update
  std::uint32_t leadMax;    ///< ticks, window maximum lead time
  std::uint16_t seriesRows; ///< series rows written
  std::uint16_t replication; ///< replication index
  std::uint32_t pad0;       ///< zero
  std::uint64_t repSeed;    ///< replication seed
  std::uint64_t events;     ///< timer entries fired
  std::uint64_t instants;   ///< clock values visited
  std::uint64_t wip;        ///< units in the line
  std::uint64_t wipInt;     ///< unit-ticks of WIP
  std::uint64_t leadSum;    ///< ticks, window sum of lead times
  std::uint64_t snapWipInt; ///< `wipInt` at the warm-up instant
  std::uint64_t pad1[5];    ///< zero
};
static_assert(sizeof(ControlBlock) == 128);

/// Byte offsets of the arrays of a `RunState` block (Specs §5).
struct RunStateLayout {
  std::uint32_t control{}, timers{}, dirty{}, laneTime{}, laneItem{},
      occMask{}, slotItem{}, slotMask{}, outItem{}, stFlags{}, rrPtr{},
      spRR{}, spDraw{}, spRouted{}, mgRR{}, srcCreated{}, sinkCompleted{},
      beltStats{}, stationStats{}, snapBelt{}, snapStation{}, snapRouted{},
      snapSrc{}, snapSink{}, series{}, live{}, worklist{}, heap{};
  std::uint32_t total{};       ///< bytes, multiple of 64
  std::uint32_t timerCount{};  ///< stations + belts, padded to 16
  std::uint32_t heapCap{};     ///< entries in the timer heap (2 x timerCount)
  std::uint32_t dirtyWords{};  ///< ceil(nodes / 64)
  std::uint32_t rowBytes{};    ///< bytes per series row
};

/// Compiled parameters of one duration entry.
struct DurEntry {
  DurationParams params;     ///< sampler parameters
  std::uint64_t streamKey{}; ///< random stream
  double effectiveMean{};    ///< ticks, mean of the truncated distribution
};

/// Immutable engine tables (Specs §4.11). Engine order, no names, no pointers.
struct Compiled {
  // Counts
  std::uint16_t nSources{}, nSplitters{}, nMergers{}, nStations{}, nSinks{},
      nBelts{}, nStates{}, nNodes{};
  std::uint8_t maxSlots{1}; ///< largest station slot count
  std::uint32_t laneTotal{}; ///< sum of lane widths

  // Drain order
  std::vector<std::uint16_t> nodeOfPos;  ///< kind << 12 | engine index
  std::vector<std::uint16_t> levelOfPos; ///< longest path from a source
  std::vector<std::uint16_t> srcDrain, spDrain, mgDrain, stDrain, skDrain;

  // Belts
  std::vector<std::uint32_t> beltTravel;    ///< ticks
  std::vector<std::uint8_t> beltCap;        ///< units
  std::vector<std::uint8_t> beltLaneWidth;  ///< capacity rounded up to 8
  std::vector<std::uint32_t> beltLaneOffset; ///< first lane
  std::vector<std::uint16_t> beltProducerDrain, beltConsumerDrain;
  std::vector<std::uint16_t> beltConsumerStation; ///< noIndex if none
  std::vector<std::uint8_t> beltFeedSlots;  ///< slots of the consumer station
  std::vector<std::uint8_t> beltPos;        ///< position in the consumer's inputs
  std::vector<Ref> beltProducer, beltConsumer;

  // Sources
  std::vector<std::uint16_t> srcOutBelt, srcState;

  // Splitters
  std::vector<std::uint16_t> spInBelt, spOutFirst, spOutBelts;
  std::vector<std::uint8_t> spOutCount, spPolicy;
  std::vector<std::uint64_t> spStreamKey;
  std::vector<std::uint16_t> spValidOut; ///< nSplitters x nStates

  // Mergers
  std::vector<std::uint16_t> mgFirstIn, mgOutBelt;
  std::vector<std::uint8_t> mgInCount, mgPolicy;

  // Stations
  std::vector<std::uint16_t> stFirstIn, stOutBelt;
  std::vector<std::uint8_t> stInCount, stSlotCount, stPadMask, stPolicy;
  std::vector<std::uint16_t> stSlotCand; ///< nStations x 8
  std::vector<std::uint32_t> stDurFirst, stConstTotal;
  std::vector<std::uint8_t> stDurCount, stAllConst;
  std::vector<std::uint8_t> stAccept;    ///< nStations x nStates
  std::vector<std::uint16_t> stOutState; ///< nStations x nStates

  // Sinks
  std::vector<std::uint16_t> skFirstIn;
  std::vector<std::uint8_t> skInCount;

  // Global
  std::vector<std::uint8_t> finalState; ///< per state
  std::vector<DurEntry> durations;      ///< flat, stations in engine order

  // Cold block
  std::vector<std::uint8_t> stateType;   ///< item type id per state
  std::vector<std::uint64_t> stateTags;  ///< tag mask per state
  std::vector<std::uint8_t> stSlotType;  ///< nStations x 8
  std::vector<std::uint64_t> stSlotTags; ///< nStations x 8

  RunStateLayout layout; ///< contract with the run state

  /// Kind of the node at drain position `pos`.
  [[nodiscard]] NodeKind kindOfPos(std::uint16_t pos) const noexcept {
    return static_cast<NodeKind>(nodeOfPos[pos] >> 12);
  }
  /// Engine index of the node at drain position `pos`.
  [[nodiscard]] std::uint16_t indexOfPos(std::uint16_t pos) const noexcept {
    return nodeOfPos[pos] & 0x0FFF;
  }
  /// Drain position of a node.
  [[nodiscard]] std::uint16_t drainOf(Ref r) const noexcept;
};

/// Index-to-id maps, used only for reporting (Specs §2.2).
struct Names {
  std::vector<std::string> items;             ///< by type id - 1
  std::vector<std::vector<std::string>> tags; ///< per item, by tag bit
  /// Ids per kind (NodeKind 0..4, then belts), in engine order.
  std::array<std::vector<std::string>, 6> ids;
  /// Engine index to model index, per kind.
  std::array<std::vector<std::uint16_t>, 6> modelOf;
  /// Model index to engine index, per kind.
  std::array<std::vector<std::uint16_t>, 6> engineOf;

  /// Id of a component.
  [[nodiscard]] const std::string& id(Ref r) const { return ids[r.kind][r.index]; }
};

/// Result of a successful compile.
struct Compilation {
  Compiled compiled;             ///< engine tables
  RunConfig run;                 ///< run settings
  Names names;                   ///< ids for reporting
  std::vector<Warning> warnings; ///< at most 64, in path order
  MemoryEstimate memory;         ///< §9.6
};

/// @brief Validate a `Model` and compile it into engine tables.
/// @details Runs passes P0 to P8; each pass collects all its independent
///          issues and the pipeline stops after the first pass that reported
///          one.
/// @param[in] model the line description
/// @return the `Compilation`, or `Diagnostics` holding any of the codes of
///         Specs Appendix A for passes P0 to P7
/// @pre none; `compile` re-checks every limit of §3.5 and §3.6
/// @post equal Models give equal results
/// @note O(states x (stations + splitters) + components), reentrant.
/// @see Specs §4
[[nodiscard]] std::expected<Compilation, Diagnostics>
compile(const Model& model);

} // namespace LS
