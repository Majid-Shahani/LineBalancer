/// @file runner.cpp
/// @brief Job runner: coordinator, workers, ordered fold (Specs §9).
module LineSimulator;

import std;

namespace LS {

/// Shared state of one job (Specs §9.3).
struct Runner::Job {
  std::shared_ptr<const Compilation> c;
  std::uint16_t workers{1};
  std::uint16_t window{2};
  std::atomic<bool> cancel{false};
  std::unique_ptr<std::atomic<std::uint32_t>[]> progress;
  std::atomic<std::uint16_t> repsDone{0};
  std::atomic<JobState> state{JobState::Running};
  std::atomic<double> lastFraction{0.0};

  std::mutex m;
  std::condition_variable cv;
  std::uint16_t nextToTake{};
  std::uint16_t nextToFold{};
  std::vector<std::optional<Folded>> slots;
  MetricLayout layout;
  std::optional<AggregateBuilder> builder;
  std::optional<std::string> failure;
  std::string message;
  std::shared_ptr<const Report> report;

  void fail(std::string what) {
    {
      const std::lock_guard lock{m};
      if (!failure)
        failure = std::move(what);
      cancel = true;
    }
    cv.notify_all();
  }

  void work(std::uint16_t w) noexcept;
  void coordinate() noexcept;
};

namespace {
struct alignas(64) StackBuffer {
  std::array<std::byte, stackStateMax> bytes;
};
} // namespace

void Runner::Job::work(std::uint16_t w) noexcept {
  try {
    StackBuffer buffer;
    const Compiled& k{c->compiled};
    auto state{createRunState(k, buffer.bytes)};
    if (!state) {
      fail("out of memory");
      return;
    }
    const RunControl control{&cancel, &progress[w]};
    for (;;) {
      std::uint16_t r;
      {
        std::unique_lock lock{m};
        cv.wait(lock, [&] {
          return cancel || failure || nextToTake - nextToFold < window;
        });
        if (cancel || failure || nextToTake == c->run.replications)
          return;
        r = nextToTake++;
      }
      auto result{runReplication(k, c->run, *state, r, control)};
      if (!result)
        return; // cancelled
      Folded f{reduce(k, layout, *result)};
      progress[w] = 0;
      {
        const std::lock_guard lock{m};
        if (!result->deadlock)
          builder->addSeries(*result);
        slots[r % window] = std::move(f);
        ++repsDone;
        while (nextToFold < c->run.replications) {
          auto& slot{slots[nextToFold % window]};
          if (!slot || slot->replication != nextToFold)
            break;
          builder->fold(*slot);
          slot.reset();
          ++nextToFold;
        }
      }
      cv.notify_all();
    }
  } catch (const std::exception& e) {
    fail(e.what());
  } catch (...) {
    fail("unknown error");
  }
}

void Runner::Job::coordinate() noexcept {
  std::vector<std::thread> threads;
  for (std::uint16_t w{}; w < workers; ++w) {
    try {
      threads.emplace_back([this, w] { work(w); });
    } catch (...) {
      break;
    }
  }
  if (threads.empty())
    failure = "thread creation failed";
  for (auto& t : threads)
    t.join();
  if (failure) {
    message = *failure;
    builder.reset();
    state = JobState::Failed;
    return;
  }
  if (cancel) {
    builder.reset();
    state = JobState::Cancelled;
    return;
  }
  try {
    const Aggregate agg{std::move(*builder).finish()};
    builder.reset();
    const Diagnosis d{diagnose(agg, c->compiled, c->names)};
    report = std::make_shared<const Report>(
        buildReport(agg, d, c->compiled, c->names, c->warnings));
    state = JobState::Completed;
  } catch (const std::exception& e) {
    message = e.what();
    state = JobState::Failed;
  } catch (...) {
    message = "unknown error";
    state = JobState::Failed;
  }
}

std::string_view jobStateName(JobState s) noexcept {
  switch (s) {
  case JobState::Idle: return "idle";
  case JobState::Running: return "running";
  case JobState::Completed: return "completed";
  case JobState::Cancelled: return "cancelled";
  case JobState::Failed: return "failed";
  }
  return "unknown";
}

std::optional<std::uint16_t> workerCount(const MemoryEstimate& mem, std::uint16_t reps,
                                         const RunnerOptions& o) {
  const std::uint64_t perWorker{(mem.runStateBytes > stackStateMax ? mem.runStateBytes : 0) +
                                2 * mem.foldedBytes};
  const std::uint64_t fixed{mem.seriesAccBytes + mem.rankingBytes + mem.reportBytes +
                            24 * mem.metricCount};
  if (fixed + perWorker > o.maxJobBytes)
    return std::nullopt;
  std::uint64_t w{std::max<std::uint64_t>(1, reps)};
  w = std::min<std::uint64_t>(w, std::max(1u, std::thread::hardware_concurrency()));
  if (o.maxWorkers > 0)
    w = std::min<std::uint64_t>(w, o.maxWorkers);
  if (perWorker > 0)
    w = std::min(w, (o.maxJobBytes - fixed) / perWorker);
  return static_cast<std::uint16_t>(std::max<std::uint64_t>(1, w));
}

Runner::Runner(RunnerOptions options) : options_{options} {}

Runner::~Runner() {
  std::thread t;
  {
    const std::lock_guard lock{mutex_};
    if (job_) {
      {
        const std::lock_guard jl{job_->m};
        job_->cancel = true;
      }
      job_->cv.notify_all();
    }
    t = std::move(coordinator_);
  }
  if (t.joinable())
    t.join();
}

std::expected<void, StartError> Runner::start(std::shared_ptr<const Compilation> c) {
  const std::lock_guard lock{mutex_};
  if (job_ && job_->state == JobState::Running)
    return std::unexpected{StartError::Busy};
  const auto w{workerCount(c->memory, c->run.replications, options_)};
  if (!w)
    return std::unexpected{StartError::ResourceExhausted};
  if (coordinator_.joinable())
    coordinator_.join(); // the previous job has finished
  auto job{std::make_shared<Job>()};
  try {
    job->c = std::move(c);
    job->workers = *w;
    job->window = static_cast<std::uint16_t>(2 * *w);
    job->progress = std::make_unique<std::atomic<std::uint32_t>[]>(*w);
    job->slots.resize(job->window);
    job->layout = makeMetricLayout(job->c->compiled);
    job->builder.emplace(job->c->compiled, job->c->run);
    coordinator_ = std::thread{[job] { job->coordinate(); }};
  } catch (...) {
    return std::unexpected{StartError::ResourceExhausted};
  }
  job_ = std::move(job);
  return {};
}

JobStatus Runner::status() const {
  std::shared_ptr<Job> job;
  {
    const std::lock_guard lock{mutex_};
    job = job_;
  }
  JobStatus s;
  if (!job)
    return s;
  s.state = job->state;
  s.repsTotal = job->c->run.replications;
  s.repsDone = job->repsDone;
  if (s.state == JobState::Failed)
    s.message = job->message;
  if (s.state == JobState::Completed) {
    s.fraction = 1.0;
    return s;
  }
  double f{static_cast<double>(s.repsDone)};
  for (std::uint16_t w{}; w < job->workers; ++w)
    f += static_cast<double>(job->progress[w].load()) / job->c->run.horizon;
  f = std::clamp(f / s.repsTotal, 0.0, std::nextafter(1.0, 0.0));
  double last{job->lastFraction.load()};
  while (f > last && !job->lastFraction.compare_exchange_weak(last, f)) {
  }
  s.fraction = std::max(f, last);
  return s;
}

std::expected<void, CancelError> Runner::cancel() {
  const std::lock_guard lock{mutex_};
  if (!job_)
    return std::unexpected{CancelError::NoJob};
  if (job_->state != JobState::Running)
    return std::unexpected{CancelError::NotRunning};
  {
    const std::lock_guard jl{job_->m};
    job_->cancel = true;
  }
  job_->cv.notify_all();
  return {};
}

std::expected<std::shared_ptr<const Report>, ResultError> Runner::result() const {
  const std::lock_guard lock{mutex_};
  if (!job_)
    return std::unexpected{ResultError::NoJob};
  switch (job_->state.load()) {
  case JobState::Completed: return job_->report;
  case JobState::Cancelled: return std::unexpected{ResultError::Cancelled};
  case JobState::Failed: return std::unexpected{ResultError::Failed};
  default: return std::unexpected{ResultError::NotFinished};
  }
}

void Runner::wait() {
  std::thread t;
  {
    const std::lock_guard lock{mutex_};
    t = std::move(coordinator_);
  }
  if (t.joinable())
    t.join();
}

} // namespace LS
