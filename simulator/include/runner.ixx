/// @file runner.ixx
/// @brief Partition `LineSimulator:runner`: the job runner, which executes
///        the replications of one compilation on worker threads.
/// @see Specs §9
export module LineSimulator:runner;

import std;
import :model;
import :compile;
import :report;

export namespace LS {

/// Job states (Specs §9.2).
enum class JobState : std::uint8_t { Idle, Running, Completed, Cancelled, Failed };

/// @brief JSON spelling of a job state.
[[nodiscard]] std::string_view jobStateName(JobState s) noexcept;

/// Snapshot of the job (Specs §9.2).
struct JobStatus {
  JobState state{JobState::Idle};
  std::uint16_t repsDone{};
  std::uint16_t repsTotal{};
  double fraction{};
  std::string message; ///< only for Failed
};

/// Runner settings.
struct RunnerOptions {
  std::uint16_t maxWorkers{0};               ///< 0 = hardware_concurrency
  std::uint64_t maxJobBytes{defaultJobBytes}; ///< memory budget per job
};

enum class StartError : std::uint8_t { Busy, ResourceExhausted };
enum class CancelError : std::uint8_t { NoJob, NotRunning };
enum class ResultError : std::uint8_t { NoJob, NotFinished, Cancelled, Failed };

/// @brief Number of workers a job would use (Specs §9.1, §9.6).
/// @param[in] memory the compile estimate
/// @param[in] replications replications of the job
/// @param[in] options runner settings
/// @return W >= 1, or empty when the job does not fit the budget
[[nodiscard]] std::optional<std::uint16_t> workerCount(const MemoryEstimate& memory,
                                                       std::uint16_t replications,
                                                       const RunnerOptions& options);

/// Runs one job at a time (Specs §9). Every member function is thread safe
/// and none blocks on the simulation.
class Runner {
public:
  explicit Runner(RunnerOptions options = {});
  ~Runner();
  Runner(const Runner&) = delete;
  Runner& operator=(const Runner&) = delete;

  /// @brief Start a job; replaces a finished job and its report.
  [[nodiscard]] std::expected<void, StartError>
  start(std::shared_ptr<const Compilation> compilation);
  /// @brief A copy of the job status.
  [[nodiscard]] JobStatus status() const;
  /// @brief Ask the running job to stop.
  [[nodiscard]] std::expected<void, CancelError> cancel();
  /// @brief The report of a completed job.
  [[nodiscard]] std::expected<std::shared_ptr<const Report>, ResultError> result() const;
  /// @brief Block until the current job is no longer Running (tests, shutdown).
  void wait();

  struct Job;

private:
  RunnerOptions options_;
  mutable std::mutex mutex_;
  std::shared_ptr<Job> job_;
  std::thread coordinator_;
};

} // namespace LS
