module;

#include <cassert>

/// @file engine.cpp
/// @brief Implementation of `LineSimulator:engine`: the instant loop, the
///        kernels, lazy accounting and deadlock analysis.
module LineSimulator;

import std;

namespace LS {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

constexpr u8 flagWorking{1};
constexpr u8 flagHolding{2};

/// State code from (working, holding, missing slots), Specs §5.4.
constexpr u8 stateCode(bool working, bool holding, u8 missing) noexcept {
  if (working)
    return codeWorking;
  if (holding)
    return codeBlocked;
  if (missing == 0)
    return codeReady;
  if (std::popcount(missing) == 1)
    return static_cast<u8>(codeStarved0 + std::countr_zero(missing));
  return codeStarvedMulti;
}

constexpr auto stateCodeTable{[] {
  std::array<u8, 1024> t{};
  for (u32 i{}; i < 1024; ++i)
    t[i] = stateCode((i >> 9) & 1, (i >> 8) & 1, static_cast<u8>(i & 0xFF));
  return t;
}()};

template <typename T>
T* at(std::byte* base, u32 offset) noexcept {
  return reinterpret_cast<T*>(base + offset);
}

/// One entry in the binary min-heap timer (Specs §6.4 Variant B).
struct TimerEntry {
  u32 time;  ///< scheduled tick
  u32 index; ///< timer slot in [0, nStations + nBelts)
};
static_assert(sizeof(TimerEntry) == 8);

/// Typed views of the arrays of one run-state block.
struct View {
  ControlBlock* ctl;
  u32* timers;
  u64* dirty;
  u32* laneTime;
  u64* laneItem;
  u64* occMask;
  u64* slotItem;
  u8* slotMask;
  u64* outItem;
  u8* stFlags;
  u8* rrPtr;
  u8* spRR;
  u64* spDraw;
  u64* spRouted;
  u8* mgRR;
  u64* srcCreated;
  u64* sinkCompleted;
  BeltStats* bs;
  StationStats* ss;
  BeltStats* snapB;
  StationStats* snapS;
  u64* snapRouted;
  u64* snapSrc;
  u64* snapSink;
  std::byte* series;
  u8* live;
  u16* worklist;
  TimerEntry* heap;

  View(std::byte* b, const RunStateLayout& L) noexcept
      : ctl{at<ControlBlock>(b, L.control)}, timers{at<u32>(b, L.timers)},
        dirty{at<u64>(b, L.dirty)}, laneTime{at<u32>(b, L.laneTime)},
        laneItem{at<u64>(b, L.laneItem)}, occMask{at<u64>(b, L.occMask)},
        slotItem{at<u64>(b, L.slotItem)}, slotMask{at<u8>(b, L.slotMask)},
        outItem{at<u64>(b, L.outItem)}, stFlags{at<u8>(b, L.stFlags)},
        rrPtr{at<u8>(b, L.rrPtr)}, spRR{at<u8>(b, L.spRR)},
        spDraw{at<u64>(b, L.spDraw)}, spRouted{at<u64>(b, L.spRouted)},
        mgRR{at<u8>(b, L.mgRR)}, srcCreated{at<u64>(b, L.srcCreated)},
        sinkCompleted{at<u64>(b, L.sinkCompleted)},
        bs{at<BeltStats>(b, L.beltStats)}, ss{at<StationStats>(b, L.stationStats)},
        snapB{at<BeltStats>(b, L.snapBelt)}, snapS{at<StationStats>(b, L.snapStation)},
        snapRouted{at<u64>(b, L.snapRouted)}, snapSrc{at<u64>(b, L.snapSrc)},
        snapSink{at<u64>(b, L.snapSink)}, series{b + L.series},
        live{at<u8>(b, L.live)}, worklist{at<u16>(b, L.worklist)},
        heap{at<TimerEntry>(b, L.heap)} {}
};

/// One replication in progress.
class Sim {
public:
  Sim(const Compiled& k, const RunConfig& rc, RunState& st, bool useHeap) noexcept
      : k_{k}, rc_{rc}, v_{st.data(), k.layout}, S_{k.nStates}, useHeap_{useHeap} {}

  std::expected<RunResult, RunError> run(RunControl control);

private:
  const Compiled& k_;
  const RunConfig& rc_;
  View v_;
  std::size_t S_;
  bool useHeap_{false};
  u32 heapSize_{0};
#ifndef NDEBUG
  bool draining_{false};
  u16 curDrainPos_{0};
#endif

  // --- small helpers -------------------------------------------------------
  [[nodiscard]] u32 now() const noexcept { return v_.ctl->now; }
  void markDirty(u16 pos) noexcept {
#ifndef NDEBUG
    if (draining_)
      assert(pos > curDrainPos_);
#endif
    v_.dirty[pos >> 6] |= u64{1} << (pos & 63);
  }

  // --- binary min-heap timers (Specs §6.4 Variant B) -----------------------
  void heapRebuild() noexcept {
    const u32 nTimers{static_cast<u32>(k_.nStations) + k_.nBelts};
    heapSize_ = 0;
    for (u32 i{}; i < nTimers; ++i)
      if (v_.timers[i] != timeInf)
        v_.heap[heapSize_++] = {v_.timers[i], i};
    for (u32 i{heapSize_ / 2}; i-- > 0;)
      heapSiftDown(i);
  }

  void heapSiftDown(u32 i) noexcept {
    const TimerEntry e{v_.heap[i]};
    for (;;) {
      u32 child{2u * i + 1u};
      if (child >= heapSize_)
        break;
      if (child + 1u < heapSize_ && v_.heap[child + 1u].time < v_.heap[child].time)
        ++child;
      if (e.time <= v_.heap[child].time)
        break;
      v_.heap[i] = v_.heap[child];
      i = child;
    }
    v_.heap[i] = e;
  }

  void heapPush(u32 time, u32 index) noexcept {
    if (heapSize_ == k_.layout.heapCap) {
      heapRebuild();
      return;
    }
    u32 i{heapSize_++};
    while (i > 0) {
      const u32 parent{(i - 1u) >> 1};
      if (v_.heap[parent].time <= time)
        break;
      v_.heap[i] = v_.heap[parent];
      i = parent;
    }
    v_.heap[i] = {time, index};
  }

  TimerEntry heapPop() noexcept {
    const TimerEntry top{v_.heap[0]};
    --heapSize_;
    if (heapSize_ > 0) {
      v_.heap[0] = v_.heap[heapSize_];
      heapSiftDown(0);
    }
    return top;
  }

  [[nodiscard]] u32 heapMin() noexcept {
    while (heapSize_ > 0) {
      const TimerEntry top{v_.heap[0]};
      if (v_.timers[top.index] == top.time)
        return top.time;
      heapPop(); // discard stale entry
    }
    return timeInf;
  }

  [[nodiscard]] u32 arrayMin(u32 nTimers) const noexcept {
    u32 best{timeInf};
    for (u32 i{}; i < nTimers; ++i)
      best = std::min(best, v_.timers[i]);
    return best;
  }
  [[nodiscard]] u64 capMask(u16 b) const noexcept {
    const u32 cap{k_.beltCap[b]};
    return cap >= 64 ? ~u64{0} : (u64{1} << cap) - 1;
  }
  [[nodiscard]] u32 occ(u16 b) const noexcept {
    return static_cast<u32>(std::popcount(v_.occMask[b]));
  }
  [[nodiscard]] bool full(u16 b) const noexcept { return occ(b) >= k_.beltCap[b]; }
  /// Occupied lanes with `laneTime <= t`.
  [[nodiscard]] u64 availMask(u16 b, u32 t) const noexcept {
    u64 m{v_.occMask[b]};
    u64 out{};
    const u32 off{k_.beltLaneOffset[b]};
    while (m) {
      const int i{std::countr_zero(m)};
      m &= m - 1;
      if (v_.laneTime[off + i] <= t)
        out |= u64{1} << i;
    }
    return out;
  }
  [[nodiscard]] u16 stateOf(u64 item) const noexcept { return static_cast<u16>(item & 0xFFFF); }

  // --- accounting (Specs §5.7) ---------------------------------------------
  [[nodiscard]] bool consumerLimited(u16 b) const noexcept {
    const u16 cs{k_.beltConsumerStation[b]};
    if (cs == noIndex)
      return true;
    const u8 fl{v_.stFlags[cs]};
    if (fl & (flagWorking | flagHolding))
      return false;
    return (static_cast<u8>(~v_.slotMask[cs]) & k_.beltFeedSlots[b]) != 0;
  }

  void flushBelt(u16 b) noexcept {
    BeltStats& s{v_.bs[b]};
    const u32 t{now()};
    const u32 dt{t - s.since};
    if (dt == 0)
      return;
    const u32 o{occ(b)};
    // Availability is constant over [since, now): an arrival is a timer
    // instant that flushes the belt first.
    const u32 avail{t == 0 ? 0u : static_cast<u32>(std::popcount(availMask(b, t - 1)))};
    s.occInt += u64{o} * dt;
    s.waitInt += u64{avail} * dt;
    const bool isFull{o == k_.beltCap[b]};
    if (isFull)
      s.fullTicks += dt;
    if (o == 0)
      s.emptyTicks += dt;
    if (avail > 0)
      s.backlogTicks += dt;
    const bool act{isFull && avail == 0};
    if (act) {
      s.transitTicks += dt;
      if (consumerLimited(b))
        s.limitTicks += dt;
      s.active = 1;
    } else if (s.active) {
      ++s.periods;
      s.active = 0;
    }
    s.since = t;
  }

  void flushStation(u16 e) noexcept {
    StationStats& s{v_.ss[e]};
    const u32 t{now()};
    const u32 dt{t - s.since};
    if (dt != 0) {
      s.codeTicks[s.code] += dt;
      if (s.code >= codeStarved0 && s.code <= codeStarvedMulti) {
        u8 missing{static_cast<u8>(~v_.slotMask[e])};
        while (missing) {
          s.starvedSlotTicks[std::countr_zero(missing)] += dt;
          missing &= static_cast<u8>(missing - 1);
        }
      }
      if (s.code == codeWorking)
        s.active = 1;
      else if (s.active) {
        ++s.periods;
        s.active = 0;
      }
      s.since = t;
    }
    const u16 first{k_.stFirstIn[e]};
    for (u16 p{}; p < k_.stInCount[e]; ++p)
      flushBelt(static_cast<u16>(first + p));
  }

  void flushLine() noexcept {
    ControlBlock& c{*v_.ctl};
    c.wipInt += c.wip * (c.now - c.wipSince);
    c.wipSince = c.now;
  }

  void flushAll() noexcept {
    for (u16 e{}; e < k_.nStations; ++e)
      flushStation(e);
    for (u16 b{}; b < k_.nBelts; ++b)
      flushBelt(b);
    flushLine();
  }

  // --- primitives (Specs §7.1) ---------------------------------------------
  void setBeltTimer(u16 b, u32 t) noexcept {
    const u32 idx{static_cast<u32>(k_.nStations) + b};
    u32& timer{v_.timers[idx]};
    if (t < timer) {
      timer = t;
      if (useHeap_)
        heapPush(t, idx);
    }
  }

  void push(u16 b, u64 word) noexcept {
    flushBelt(b);
    const u32 off{k_.beltLaneOffset[b]};
    const int lane{std::countr_zero(~v_.occMask[b] & capMask(b))};
    assert(v_.laneTime[off + lane] == timeInf && v_.laneItem[off + lane] == emptyItem);
    const u32 lt{now() + k_.beltTravel[b]};
    v_.laneTime[off + lane] = lt;
    v_.laneItem[off + lane] = word;
    v_.occMask[b] |= u64{1} << lane;
    ++v_.bs[b].entered;
    setBeltTimer(b, lt);
  }

  u64 take(u16 b, int lane) noexcept {
    flushBelt(b);
    const u32 off{k_.beltLaneOffset[b]};
    const u64 word{v_.laneItem[off + lane]};
    const u32 lt{v_.laneTime[off + lane]};
    v_.laneItem[off + lane] = emptyItem;
    v_.laneTime[off + lane] = timeInf;
    v_.occMask[b] &= ~(u64{1} << lane);
    BeltStats& s{v_.bs[b]};
    ++s.taken;
    s.sojourn += now() - (lt - k_.beltTravel[b]);
    markDirty(k_.beltProducerDrain[b]);
    return word;
  }

  [[nodiscard]] u32 nextLaneTimeAfter(u16 b, u32 t) const noexcept {
    u64 m{v_.occMask[b]};
    u32 best{timeInf};
    const u32 off{k_.beltLaneOffset[b]};
    while (m) {
      const int i{std::countr_zero(m)};
      m &= m - 1;
      const u32 lt{v_.laneTime[off + i]};
      if (lt > t)
        best = std::min(best, lt);
    }
    return best;
  }

  /// Selection key of Specs §7.8.
  [[nodiscard]] u64 selectionKey(u8 policy, u32 p, u8 rr, u8 inCount, u32 laneTime,
                                 u32 age) const noexcept {
    switch (static_cast<InputPolicy>(policy)) {
    case InputPolicy::FirstBlocked:
      return (u64{laneTime} << 32) | age;
    case InputPolicy::OldestFirst:
      return (u64{age} << 32) | laneTime;
    case InputPolicy::Priority:
      return (u64{p} << 32) | laneTime;
    case InputPolicy::RoundRobin:
      return (u64{(p + inCount - rr) % inCount} << 32) | laneTime;
    }
    return 0;
  }

  // --- kernels (Specs §7) --------------------------------------------------
  void source(u16 e) noexcept {
    const u16 b{k_.srcOutBelt[e]};
    const u32 n{k_.beltCap[b] - occ(b)};
    if (n == 0)
      return;
    flushBelt(b);
    flushLine();
    const u32 off{k_.beltLaneOffset[b]};
    const u32 lt{now() + k_.beltTravel[b]};
    const u64 word{(u64{now()} << 32) | k_.srcState[e]};
    for (u32 i{}; i < n; ++i) {
      const int lane{std::countr_zero(~v_.occMask[b] & capMask(b))};
      assert(v_.laneTime[off + lane] == timeInf && v_.laneItem[off + lane] == emptyItem);
      v_.laneTime[off + lane] = lt;
      v_.laneItem[off + lane] = word;
      v_.occMask[b] |= u64{1} << lane;
    }
    v_.bs[b].entered += n;
    v_.srcCreated[e] += n;
    v_.ctl->wip += n;
    setBeltTimer(b, lt);
  }

  void sink(u16 e) noexcept {
    const u16 first{k_.skFirstIn[e]};
    for (u16 p{}; p < k_.skInCount[e]; ++p) {
      const u16 b{static_cast<u16>(first + p)};
      u64 m{availMask(b, now())};
      const u32 off{k_.beltLaneOffset[b]};
      while (m) {
        const int lane{std::countr_zero(m)};
        m &= m - 1;
        const u64 item{v_.laneItem[off + lane]};
        assert(k_.finalState[stateOf(item)] == 1);
        if (!k_.finalState[stateOf(item)])
          continue;
        take(b, lane);
        flushLine();
        ControlBlock& c{*v_.ctl};
        --c.wip;
        if (now() >= rc_.warmupTicks) {
          const u32 lead{now() - static_cast<u32>(item >> 32)};
          c.leadSum += lead;
          c.leadMax = std::max(c.leadMax, lead);
        }
        ++v_.sinkCompleted[e];
      }
    }
  }

  void splitter(u16 e) noexcept {
    const u16 in{k_.spInBelt[e]};
    const u16 first{k_.spOutFirst[e]};
    const u8 outCount{k_.spOutCount[e]};
    const u32 off{k_.beltLaneOffset[in]};
    u64 tried{};
    for (;;) {
      const u64 avail{availMask(in, now()) & ~tried};
      if (avail == 0)
        break;
      // Lowest (laneTime, lane).
      int lane{-1};
      u32 bestTime{timeInf};
      for (u64 m{avail}; m; m &= m - 1) {
        const int i{std::countr_zero(m)};
        if (v_.laneTime[off + i] < bestTime) {
          bestTime = v_.laneTime[off + i];
          lane = i;
        }
      }
      tried |= u64{1} << lane;
      const u16 state{stateOf(v_.laneItem[off + lane])};
      const u16 valid{k_.spValidOut[e * S_ + state]};
      u16 cand{};
      for (u8 j{}; j < outCount; ++j)
        if (((valid >> j) & 1) && !full(k_.spOutBelts[first + j]))
          cand |= static_cast<u16>(1u << j);
      if (cand == 0)
        continue;
      u8 j{};
      switch (static_cast<OutputPolicy>(k_.spPolicy[e])) {
      case OutputPolicy::ShortestQueue: {
        u32 best{~0u};
        for (u16 m{cand}; m; m &= static_cast<u16>(m - 1)) {
          const u8 jj{static_cast<u8>(std::countr_zero(m))};
          const u32 o{occ(k_.spOutBelts[first + jj])};
          if (o < best) {
            best = o;
            j = jj;
          }
        }
        break;
      }
      case OutputPolicy::RoundRobin: {
        const u8 start{v_.spRR[e]};
        for (u8 step{}; step < outCount; ++step) {
          const u8 jj{static_cast<u8>((start + step) % outCount)};
          if ((cand >> jj) & 1) {
            j = jj;
            break;
          }
        }
        v_.spRR[e] = static_cast<u8>((j + 1) % outCount);
        break;
      }
      case OutputPolicy::Random: {
        const double u{uniform(v_.ctl->repSeed, k_.spStreamKey[e], v_.spDraw[e])};
        ++v_.spDraw[e];
        auto kth{static_cast<int>(u * std::popcount(cand))};
        u16 m{cand};
        while (kth-- > 0)
          m &= static_cast<u16>(m - 1);
        j = static_cast<u8>(std::countr_zero(m));
        break;
      }
      case OutputPolicy::FillFirst:
        j = static_cast<u8>(std::countr_zero(cand));
        break;
      }
      const u64 word{take(in, lane)};
      push(k_.spOutBelts[first + j], word);
      ++v_.spRouted[e * 16 + j];
    }
  }

  void merger(u16 e) noexcept {
    const u16 out{k_.mgOutBelt[e]};
    const u16 first{k_.mgFirstIn[e]};
    const u8 inCount{k_.mgInCount[e]};
    const u8 policy{k_.mgPolicy[e]};
    while (!full(out)) {
      u64 bestKey{~u64{0}};
      u16 bestBelt{noIndex};
      int bestLane{-1};
      u8 bestPos{};
      for (u8 p{}; p < inCount; ++p) {
        const u16 b{static_cast<u16>(first + p)};
        const u32 off{k_.beltLaneOffset[b]};
        for (u64 m{availMask(b, now())}; m; m &= m - 1) {
          const int lane{std::countr_zero(m)};
          const u64 item{v_.laneItem[off + lane]};
          const u64 key{selectionKey(policy, p, v_.mgRR[e], inCount,
                                     v_.laneTime[off + lane], static_cast<u32>(item >> 32))};
          if (key < bestKey) {
            bestKey = key;
            bestBelt = b;
            bestLane = lane;
            bestPos = p;
          }
        }
      }
      if (bestBelt == noIndex)
        break;
      const u64 word{take(bestBelt, bestLane)};
      push(out, word);
      if (static_cast<InputPolicy>(policy) == InputPolicy::RoundRobin)
        v_.mgRR[e] = static_cast<u8>((bestPos + 1) % inCount);
    }
  }

  void pull(u16 e) noexcept {
    const u8 slots{k_.stSlotCount[e]};
    const u16 first{k_.stFirstIn[e]};
    const u8 inCount{k_.stInCount[e]};
    const u8 policy{k_.stPolicy[e]};
    const u8* accept{&k_.stAccept[e * S_]};
    for (u8 sl{}; sl < slots; ++sl) {
      if ((v_.slotMask[e] >> sl) & 1)
        continue;
      u64 bestKey{~u64{0}};
      u16 bestBelt{noIndex};
      int bestLane{-1};
      u8 bestPos{};
      const u8 rr{v_.rrPtr[e * k_.maxSlots + sl]};
      for (u16 cand{k_.stSlotCand[e * 8 + sl]}; cand; cand &= static_cast<u16>(cand - 1)) {
        const u8 p{static_cast<u8>(std::countr_zero(cand))};
        const u16 b{static_cast<u16>(first + p)};
        const u32 off{k_.beltLaneOffset[b]};
        for (u64 m{availMask(b, now())}; m; m &= m - 1) {
          const int lane{std::countr_zero(m)};
          const u64 item{v_.laneItem[off + lane]};
          if (!((accept[stateOf(item)] >> sl) & 1))
            continue;
          const u64 key{selectionKey(policy, p, rr, inCount, v_.laneTime[off + lane],
                                     static_cast<u32>(item >> 32))};
          if (key < bestKey) {
            bestKey = key;
            bestBelt = b;
            bestLane = lane;
            bestPos = p;
          }
        }
      }
      if (bestBelt == noIndex)
        continue;
      flushStation(e);
      v_.slotItem[e * k_.maxSlots + sl] = take(bestBelt, bestLane);
      v_.slotMask[e] |= static_cast<u8>(1u << sl);
      if (static_cast<InputPolicy>(policy) == InputPolicy::RoundRobin)
        v_.rrPtr[e * k_.maxSlots + sl] = static_cast<u8>((bestPos + 1) % inCount);
    }
  }

  void station(u16 e) noexcept {
    u8& fl{v_.stFlags[e]};
    const u16 out{k_.stOutBelt[e]};
    // 1. Finish.
    if ((fl & flagWorking) && v_.timers[e] <= now()) {
      flushStation(e);
      fl = flagHolding;
      v_.timers[e] = timeInf;
      ++v_.ss[e].jobsDone;
    }
    // 2. Push.
    if ((fl & flagHolding) && !full(out)) {
      flushStation(e);
      push(out, v_.outItem[e]);
      v_.outItem[e] = emptyItem;
      fl &= static_cast<u8>(~flagHolding);
    }
    // 3. Pull.
    pull(e);
    // 4. Start.
    if (fl == 0 && v_.slotMask[e] == 0xFF) {
      flushStation(e);
      flushLine();
      const u8 slots{k_.stSlotCount[e]};
      u64* slot{&v_.slotItem[e * k_.maxSlots]};
      u32 minAge{timeInf};
      for (u8 sl{}; sl < slots; ++sl)
        minAge = std::min(minAge, static_cast<u32>(slot[sl] >> 32));
      const u16 outState{k_.stOutState[e * S_ + stateOf(slot[0])]};
      v_.outItem[e] = (u64{minAge} << 32) | outState;
      u32 total{};
      if (k_.stAllConst[e]) {
        total = k_.stConstTotal[e];
      } else {
        const u64 counter{v_.ss[e].jobsStarted};
        const u32 firstDur{k_.stDurFirst[e]};
        for (u8 i{}; i < k_.stDurCount[e]; ++i) {
          const DurEntry& d{k_.durations[firstDur + i]};
          total += d.params.kind == DurKind::Constant
                       ? d.params.constVal
                       : sampleDuration(d.params,
                                        uniform(v_.ctl->repSeed, d.streamKey, counter));
        }
      }
      const u32 finishTime{now() + total};
      v_.timers[e] = finishTime;
      if (useHeap_)
        heapPush(finishTime, e);
      fl = flagWorking;
      ++v_.ss[e].jobsStarted;
      v_.ctl->wip -= slots - 1u;
      for (u8 sl{}; sl < slots; ++sl)
        slot[sl] = emptyItem;
      v_.slotMask[e] = k_.stPadMask[e];
      pull(e);
    }
    // 5. Close.
    const u8 missing{static_cast<u8>(~v_.slotMask[e])};
    v_.ss[e].code = stateCodeTable[((fl & flagWorking) ? 512u : 0u) |
                                   ((fl & flagHolding) ? 256u : 0u) | missing];
  }

  void runKernel(u16 pos) noexcept {
    const u16 idx{k_.indexOfPos(pos)};
    switch (k_.kindOfPos(pos)) {
    case NodeKind::Source: source(idx); break;
    case NodeKind::Splitter: splitter(idx); break;
    case NodeKind::Merger: merger(idx); break;
    case NodeKind::Station: station(idx); break;
    case NodeKind::Sink: sink(idx); break;
    }
  }

  void drain() noexcept {
    const u32 words{k_.layout.dirtyWords};
#ifndef NDEBUG
    draining_ = true;
#endif
    for (u32 w{}; w < words; ++w) {
      while (v_.dirty[w] != 0) {
        const int bit{std::countr_zero(v_.dirty[w])};
        v_.dirty[w] &= v_.dirty[w] - 1;
        const u16 pos{static_cast<u16>(w * 64 + static_cast<u32>(bit))};
#ifndef NDEBUG
        curDrainPos_ = pos;
#endif
        runKernel(pos);
      }
    }
#ifndef NDEBUG
    draining_ = false;
#endif
  }

  // --- samples (Specs §5.8) ------------------------------------------------
  void snapshot() noexcept {
    std::memcpy(v_.snapB, v_.bs, sizeof(BeltStats) * k_.nBelts);
    std::memcpy(v_.snapS, v_.ss, sizeof(StationStats) * k_.nStations);
    std::memcpy(v_.snapRouted, v_.spRouted, 128u * k_.nSplitters);
    std::memcpy(v_.snapSrc, v_.srcCreated, 8u * k_.nSources);
    std::memcpy(v_.snapSink, v_.sinkCompleted, 8u * k_.nSinks);
    v_.ctl->snapWipInt = v_.ctl->wipInt;
  }

  void appendRow() noexcept {
    std::byte* row{v_.series + std::size_t{v_.ctl->seriesRows} * k_.layout.rowBytes};
    auto put32{[&](u32 x) { std::memcpy(row, &x, 4); row += 4; }};
    auto put64{[&](u64 x) { std::memcpy(row, &x, 8); row += 8; }};
    u64 completed{};
    for (u16 e{}; e < k_.nSinks; ++e)
      completed += v_.sinkCompleted[e];
    put32(now());
    put32(0);
    put64(completed);
    put64(v_.ctl->wipInt);
    for (u16 e{}; e < k_.nStations; ++e) {
      const StationStats& s{v_.ss[e]};
      u32 starved{};
      for (int c{codeStarved0}; c <= codeStarvedMulti; ++c)
        starved += s.codeTicks[c];
      put32(s.codeTicks[codeWorking]);
      put32(s.codeTicks[codeBlocked]);
      put32(starved);
      put32(static_cast<u32>(s.jobsDone));
      put32(s.periods);
    }
    for (u16 b{}; b < k_.nBelts; ++b) {
      const BeltStats& s{v_.bs[b]};
      put64(s.occInt);
      put64(s.taken);
      put32(s.fullTicks);
      put32(s.limitTicks);
      put32(s.backlogTicks);
      put32(s.transitTicks);
      put32(s.periods);
      put32(0);
    }
    ++v_.ctl->seriesRows;
  }

  // --- deadlock analysis (Specs §6.6) --------------------------------------
  [[nodiscard]] bool hasTransit(u16 b) const noexcept {
    return v_.occMask[b] != availMask(b, now());
  }
  [[nodiscard]] bool holdsMatching(u16 b, u16 e, u8 sl) const noexcept {
    const u32 off{k_.beltLaneOffset[b]};
    for (u64 m{v_.occMask[b]}; m; m &= m - 1) {
      const int i{std::countr_zero(m)};
      if ((k_.stAccept[e * S_ + stateOf(v_.laneItem[off + i])] >> sl) & 1)
        return true;
    }
    return false;
  }
  [[nodiscard]] bool liveConsumer(u16 b) const noexcept { return v_.live[k_.beltConsumerDrain[b]]; }
  [[nodiscard]] bool liveProducer(u16 b) const noexcept { return v_.live[k_.beltProducerDrain[b]]; }

  [[nodiscard]] bool splitterHasRoomFor(u16 e, u64 avail) const noexcept {
    const u16 in{k_.spInBelt[e]};
    const u32 off{k_.beltLaneOffset[in]};
    const u16 first{k_.spOutFirst[e]};
    for (u64 m{avail}; m; m &= m - 1) {
      const u16 valid{k_.spValidOut[e * S_ + stateOf(v_.laneItem[off + std::countr_zero(m)])]};
      for (u8 j{}; j < k_.spOutCount[e]; ++j) {
        const u16 ob{k_.spOutBelts[first + j]};
        if (((valid >> j) & 1) && (!full(ob) || liveConsumer(ob)))
          return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool isLive(u16 pos) const noexcept {
    const u16 e{k_.indexOfPos(pos)};
    switch (k_.kindOfPos(pos)) {
    case NodeKind::Sink:
      return true;
    case NodeKind::Source: {
      const u16 b{k_.srcOutBelt[e]};
      return !full(b) || liveConsumer(b);
    }
    case NodeKind::Station: {
      const u8 code{v_.ss[e].code};
      if (code == codeWorking || code == codeReady)
        return true;
      if (code == codeBlocked) {
        const u16 b{k_.stOutBelt[e]};
        return !full(b) || liveConsumer(b);
      }
      u8 missing{static_cast<u8>(~v_.slotMask[e])};
      while (missing) {
        const u8 sl{static_cast<u8>(std::countr_zero(missing))};
        missing &= static_cast<u8>(missing - 1);
        bool ok{false};
        for (u16 c{k_.stSlotCand[e * 8 + sl]}; c && !ok; c &= static_cast<u16>(c - 1)) {
          const u16 b{static_cast<u16>(k_.stFirstIn[e] + std::countr_zero(c))};
          ok = holdsMatching(b, e, sl) || (!full(b) && liveProducer(b));
        }
        if (!ok)
          return false;
      }
      return true;
    }
    case NodeKind::Splitter: {
      const u16 a{k_.spInBelt[e]};
      if (hasTransit(a))
        return true;
      if (splitterHasRoomFor(e, availMask(a, now())))
        return true;
      return !full(a) && liveProducer(a);
    }
    case NodeKind::Merger: {
      const u16 out{k_.mgOutBelt[e]};
      const bool outOk{!full(out) || liveConsumer(out)};
      for (u8 p{}; p < k_.mgInCount[e]; ++p) {
        const u16 c{static_cast<u16>(k_.mgFirstIn[e] + p)};
        if (hasTransit(c))
          return true;
        if (availMask(c, now()) != 0 && outOk)
          return true;
        if (!full(c) && liveProducer(c))
          return true;
      }
      return false;
    }
    }
    return true;
  }

  /// Least fixed point of the liveness rules via an O(V + E) worklist
  /// (Specs §6.6); true if a stuck set exists.
  bool analyse() noexcept {
    const u16 n{k_.nNodes};
    std::memset(v_.live, 0, n);
    u16 head{}, tail{};
    auto markLive{[&](u16 pos) noexcept {
      if (!v_.live[pos]) {
        v_.live[pos] = 1;
        v_.worklist[tail++] = pos;
      }
    }};
    for (u16 pos{}; pos < n; ++pos)
      if (!v_.live[pos] && isLive(pos))
        markLive(pos);
    auto tryPos{[&](u16 nb) noexcept {
      if (!v_.live[nb] && isLive(nb))
        markLive(nb);
    }};
    while (head < tail) {
      const u16 pos{v_.worklist[head++]};
      const u16 e{k_.indexOfPos(pos)};
      switch (k_.kindOfPos(pos)) {
      case NodeKind::Source:
        tryPos(k_.beltConsumerDrain[k_.srcOutBelt[e]]);
        break;
      case NodeKind::Splitter:
        tryPos(k_.beltProducerDrain[k_.spInBelt[e]]);
        for (u8 j{}; j < k_.spOutCount[e]; ++j)
          tryPos(k_.beltConsumerDrain[k_.spOutBelts[k_.spOutFirst[e] + j]]);
        break;
      case NodeKind::Merger:
        for (u8 p{}; p < k_.mgInCount[e]; ++p)
          tryPos(k_.beltProducerDrain[k_.mgFirstIn[e] + p]);
        tryPos(k_.beltConsumerDrain[k_.mgOutBelt[e]]);
        break;
      case NodeKind::Station:
        for (u8 p{}; p < k_.stInCount[e]; ++p)
          tryPos(k_.beltProducerDrain[k_.stFirstIn[e] + p]);
        tryPos(k_.beltConsumerDrain[k_.stOutBelt[e]]);
        break;
      case NodeKind::Sink:
        for (u8 p{}; p < k_.skInCount[e]; ++p)
          tryPos(k_.beltProducerDrain[k_.skFirstIn[e] + p]);
        break;
      }
    }
    return tail < n;
  }

  [[nodiscard]] u8 vertexState(u16 pos) const noexcept {
    const u16 e{k_.indexOfPos(pos)};
    switch (k_.kindOfPos(pos)) {
    case NodeKind::Station:
      return v_.ss[e].code;
    case NodeKind::Splitter:
      return availMask(k_.spInBelt[e], now()) ? waitingForRoom : waitingForSupply;
    case NodeKind::Merger:
      for (u8 p{}; p < k_.mgInCount[e]; ++p)
        if (availMask(static_cast<u16>(k_.mgFirstIn[e] + p), now()))
          return waitingForRoom;
      return waitingForSupply;
    default:
      return waitingForRoom;
    }
  }

  /// Wait-for edges of a stuck node to other stuck nodes, in port order.
  [[nodiscard]] std::vector<u16> waitEdges(u16 pos) const {
    std::vector<u16> out;
    auto add{[&](u16 target) {
      if (!v_.live[target] && std::ranges::find(out, target) == out.end())
        out.push_back(target);
    }};
    const u16 e{k_.indexOfPos(pos)};
    switch (k_.kindOfPos(pos)) {
    case NodeKind::Source:
      add(k_.beltConsumerDrain[k_.srcOutBelt[e]]);
      break;
    case NodeKind::Station:
      if (v_.ss[e].code == codeBlocked) {
        add(k_.beltConsumerDrain[k_.stOutBelt[e]]);
      } else {
        u8 missing{static_cast<u8>(~v_.slotMask[e])};
        while (missing) {
          const u8 sl{static_cast<u8>(std::countr_zero(missing))};
          missing &= static_cast<u8>(missing - 1);
          for (u16 c{k_.stSlotCand[e * 8 + sl]}; c; c &= static_cast<u16>(c - 1))
            add(k_.beltProducerDrain[k_.stFirstIn[e] + std::countr_zero(c)]);
        }
      }
      break;
    case NodeKind::Splitter: {
      const u16 in{k_.spInBelt[e]};
      const u64 avail{availMask(in, now())};
      if (avail) {
        const u32 off{k_.beltLaneOffset[in]};
        u16 valid{};
        for (u64 m{avail}; m; m &= m - 1)
          valid |= k_.spValidOut[e * S_ + stateOf(v_.laneItem[off + std::countr_zero(m)])];
        for (u8 j{}; j < k_.spOutCount[e]; ++j) {
          const u16 ob{k_.spOutBelts[k_.spOutFirst[e] + j]};
          if (((valid >> j) & 1) && full(ob))
            add(k_.beltConsumerDrain[ob]);
        }
      } else {
        add(k_.beltProducerDrain[in]);
      }
      break;
    }
    case NodeKind::Merger:
      if (vertexState(pos) == waitingForRoom)
        add(k_.beltConsumerDrain[k_.mgOutBelt[e]]);
      else
        for (u8 p{}; p < k_.mgInCount[e]; ++p)
          add(k_.beltProducerDrain[k_.mgFirstIn[e] + p]);
      break;
    case NodeKind::Sink:
      break;
    }
    return out;
  }

  [[nodiscard]] Ref refOfPos(u16 pos) const noexcept {
    return Ref{static_cast<u8>(k_.kindOfPos(pos)), k_.indexOfPos(pos)};
  }

  DeadlockInfo deadlockInfo() const {
    DeadlockInfo info;
    info.at = v_.ctl->deadlockAt;
    const u16 n{k_.nNodes};
    u16 start{noIndex};
    for (u16 pos{}; pos < n; ++pos)
      if (!v_.live[pos]) {
        info.stuck.push_back({refOfPos(pos), vertexState(pos)});
        if (start == noIndex)
          start = pos;
      }
    if (start == noIndex)
      return info;
    std::vector<std::vector<u16>> edges(n);
    for (u16 pos{}; pos < n; ++pos)
      if (!v_.live[pos])
        edges[pos] = waitEdges(pos);
    // Iterative DFS for the first cycle.
    std::vector<u8> color(n, 0); // 0 new, 1 on stack, 2 done
    std::vector<std::pair<u16, std::size_t>> stack;
    stack.push_back({start, 0});
    color[start] = 1;
    while (!stack.empty()) {
      auto& [node, next]{stack.back()};
      if (next < edges[node].size()) {
        const u16 t{edges[node][next++]};
        if (color[t] == 1) {
          auto it{std::ranges::find_if(stack, [&](const auto& f) { return f.first == t; })};
          for (; it != stack.end(); ++it)
            info.path.push_back({refOfPos(it->first), vertexState(it->first)});
          info.cycle = true;
          return info;
        }
        if (color[t] == 0) {
          color[t] = 1;
          stack.push_back({t, 0});
        }
      } else {
        color[node] = 2;
        stack.pop_back();
      }
    }
    // No cycle: the chain along first edges.
    std::vector<bool> seen(n, false);
    for (u16 pos{start};;) {
      info.path.push_back({refOfPos(pos), vertexState(pos)});
      seen[pos] = true;
      if (edges[pos].empty() || seen[edges[pos][0]])
        break;
      pos = edges[pos][0];
    }
    return info;
  }

  // --- end of run ----------------------------------------------------------
  RunResult buildResult() const;
};

RunResult Sim::buildResult() const {
  const ControlBlock& c{*v_.ctl};
  RunResult r;
  r.replication = c.replication;
  r.repSeed = c.repSeed;
  r.endTime = c.now;
  if (c.deadlockAt != timeInf) {
    r.deadlock = deadlockInfo();
    r.windowTicks = c.now > rc_.warmupTicks ? c.now - rc_.warmupTicks : c.now;
  } else {
    r.windowTicks = rc_.windowTicks;
  }
  r.events = c.events;
  r.instants = c.instants;
  r.wipInt = c.wipInt - c.snapWipInt;
  r.leadSum = c.leadSum;
  r.leadMax = c.leadMax;
  r.srcCreated.resize(k_.nSources);
  for (u16 e{}; e < k_.nSources; ++e)
    r.srcCreated[e] = v_.srcCreated[e] - v_.snapSrc[e];
  r.sinkCompleted.resize(k_.nSinks);
  for (u16 e{}; e < k_.nSinks; ++e) {
    r.sinkCompleted[e] = v_.sinkCompleted[e] - v_.snapSink[e];
    r.finished += r.sinkCompleted[e];
  }
  r.stations.resize(k_.nStations);
  for (u16 e{}; e < k_.nStations; ++e) {
    const StationStats& a{v_.ss[e]};
    const StationStats& s{v_.snapS[e]};
    StationStats& o{r.stations[e]};
    o = StationStats{};
    for (int i{}; i < 16; ++i)
      o.codeTicks[i] = a.codeTicks[i] - s.codeTicks[i];
    for (int i{}; i < 8; ++i)
      o.starvedSlotTicks[i] = a.starvedSlotTicks[i] - s.starvedSlotTicks[i];
    o.jobsStarted = a.jobsStarted - s.jobsStarted;
    o.jobsDone = a.jobsDone - s.jobsDone;
    o.periods = a.periods - s.periods;
  }
  r.belts.resize(k_.nBelts);
  for (u16 b{}; b < k_.nBelts; ++b) {
    const BeltStats& a{v_.bs[b]};
    const BeltStats& s{v_.snapB[b]};
    BeltStats& o{r.belts[b]};
    o = BeltStats{};
    o.occInt = a.occInt - s.occInt;
    o.waitInt = a.waitInt - s.waitInt;
    o.entered = a.entered - s.entered;
    o.taken = a.taken - s.taken;
    o.sojourn = a.sojourn - s.sojourn;
    o.fullTicks = a.fullTicks - s.fullTicks;
    o.emptyTicks = a.emptyTicks - s.emptyTicks;
    o.backlogTicks = a.backlogTicks - s.backlogTicks;
    o.transitTicks = a.transitTicks - s.transitTicks;
    o.limitTicks = a.limitTicks - s.limitTicks;
    o.periods = a.periods - s.periods;
  }
  r.routed.resize(k_.nSplitters);
  for (u16 e{}; e < k_.nSplitters; ++e)
    for (int j{}; j < 16; ++j)
      r.routed[e][j] = v_.spRouted[e * 16 + j] - v_.snapRouted[e * 16 + j];

  // Series rows, unpacked.
  r.seriesRows = c.seriesRows;
  const std::size_t width{r.seriesWidth()};
  r.series.resize(width * c.seriesRows);
  for (u16 row{}; row < c.seriesRows; ++row) {
    const std::byte* p{v_.series + std::size_t{row} * k_.layout.rowBytes};
    u64* out{&r.series[row * width]};
    auto get32{[&] { u32 x; std::memcpy(&x, p, 4); p += 4; return u64{x}; }};
    auto get64{[&] { u64 x; std::memcpy(&x, p, 8); p += 8; return x; }};
    *out++ = get32();
    get32();
    *out++ = get64();
    *out++ = get64();
    for (u16 e{}; e < k_.nStations; ++e)
      for (int i{}; i < 5; ++i)
        *out++ = get32();
    for (u16 b{}; b < k_.nBelts; ++b) {
      *out++ = get64();
      *out++ = get64();
      for (int i{}; i < 5; ++i)
        *out++ = get32();
      get32();
    }
  }

  // Integrity checks over the whole run (Specs §5.10).
  i64 created{}, completed{}, consumed{}, present{};
  for (u16 e{}; e < k_.nSources; ++e)
    created += static_cast<i64>(v_.srcCreated[e]);
  for (u16 e{}; e < k_.nSinks; ++e)
    completed += static_cast<i64>(v_.sinkCompleted[e]);
  for (u16 e{}; e < k_.nStations; ++e) {
    consumed += static_cast<i64>(v_.ss[e].jobsStarted) * (k_.stSlotCount[e] - 1);
    present += std::popcount(static_cast<u8>(v_.slotMask[e] & ~k_.stPadMask[e]));
    present += v_.outItem[e] != emptyItem ? 1 : 0;
  }
  r.littleResidual.resize(k_.nBelts);
  for (u16 b{}; b < k_.nBelts; ++b) {
    present += std::popcount(v_.occMask[b]);
    i64 residence{};
    const u32 off{k_.beltLaneOffset[b]};
    for (u64 m{v_.occMask[b]}; m; m &= m - 1) {
      const u32 lt{v_.laneTime[off + std::countr_zero(m)]};
      residence += static_cast<i64>(c.now) - (static_cast<i64>(lt) - k_.beltTravel[b]);
    }
    r.littleResidual[b] = static_cast<i64>(v_.bs[b].occInt) -
                          static_cast<i64>(v_.bs[b].sojourn) - residence;
  }
  r.conservationResidual = created - completed - consumed - present;
  if (r.conservationResidual == 0)
    r.conservationResidual = static_cast<i64>(c.wip) - present;
  return r;
}

std::expected<RunResult, RunError> Sim::run(RunControl control) {
  ControlBlock& c{*v_.ctl};
  const u32 nTimers{static_cast<u32>(k_.nStations) + k_.nBelts};
  for (;;) {
    // I1 samples.
    if (c.now == c.warmAt) {
      flushAll();
      snapshot();
      c.warmAt = timeInf;
    }
    if (c.now == c.nextBucket) {
      flushAll();
      appendRow();
      if (c.deadlockAt == timeInf && analyse())
        c.deadlockAt = c.now;
      c.nextBucket = c.now < rc_.horizon
                         ? static_cast<u32>(std::min<u64>(u64{c.now} + rc_.bucketWidth, rc_.horizon))
                         : timeInf;
    }
    // I2 stop.
    if (c.deadlockAt != timeInf || c.now >= rc_.horizon) {
      flushAll();
      for (u16 b{}; b < k_.nBelts; ++b)
        if (v_.bs[b].active) {
          ++v_.bs[b].periods;
          v_.bs[b].active = 0;
        }
      for (u16 e{}; e < k_.nStations; ++e)
        if (v_.ss[e].active) {
          ++v_.ss[e].periods;
          v_.ss[e].active = 0;
        }
      return buildResult();
    }
    // I3 fire.
    if (useHeap_) {
      while (heapSize_ > 0) {
        const TimerEntry top{v_.heap[0]};
        if (v_.timers[top.index] != top.time) {
          heapPop(); // stale
          continue;
        }
        if (top.time > c.now)
          break;
        heapPop();
        ++c.events;
        if (top.index < k_.nStations) {
          markDirty(k_.stDrain[top.index]);
        } else {
          const u16 b{static_cast<u16>(top.index - k_.nStations)};
          flushBelt(b);
          const u32 nextLt{nextLaneTimeAfter(b, c.now)};
          v_.timers[top.index] = nextLt;
          if (nextLt != timeInf)
            heapPush(nextLt, top.index);
          markDirty(k_.beltConsumerDrain[b]);
        }
      }
    } else {
      for (u32 i{}; i < nTimers; ++i) {
        if (v_.timers[i] != c.now)
          continue;
        ++c.events;
        if (i < k_.nStations) {
          markDirty(k_.stDrain[i]);
        } else {
          const u16 b{static_cast<u16>(i - k_.nStations)};
          flushBelt(b);
          v_.timers[i] = nextLaneTimeAfter(b, c.now);
          markDirty(k_.beltConsumerDrain[b]);
        }
      }
    }
    // I4 drain.
    drain();
    // I5 quiet.
    const u32 minTimer{useHeap_ ? heapMin() : arrayMin(nTimers)};
    if (minTimer == timeInf && analyse()) {
      c.deadlockAt = c.now;
      continue; // I6: stop without advancing the clock.
    }
    // I6 advance.
    const u32 next{std::min({minTimer, c.nextBucket, c.warmAt, rc_.horizon})};
    assert(next > c.now);
    c.now = next;
    ++c.instants;
    if (c.instants % pollInstants == 0) {
      if (control.progress)
        control.progress->store(c.now, std::memory_order_relaxed);
      if (control.cancel && control.cancel->load(std::memory_order_relaxed))
        return std::unexpected{RunError::Cancelled};
    }
  }
}

} // namespace

RunState::~RunState() {
  if (heap_ && data_)
    ::operator delete(data_, std::align_val_t{64});
}

std::expected<RunState, EngineError>
createRunState(const Compiled& compiled, std::span<std::byte> stackBuffer, bool forceHeap) {
  const u32 bytes{compiled.layout.total};
  RunState st;
  const bool aligned{(reinterpret_cast<std::uintptr_t>(stackBuffer.data()) & 63u) == 0};
  if (!forceHeap && bytes <= stackStateMax && bytes <= stackBuffer.size() && aligned) {
    st.data_ = stackBuffer.data();
    st.heap_ = false;
  } else {
    void* p{::operator new(std::max<u32>(bytes, 64), std::align_val_t{64}, std::nothrow)};
    if (p == nullptr)
      return std::unexpected{EngineError::OutOfMemory};
    st.data_ = static_cast<std::byte*>(p);
    st.heap_ = true;
  }
  st.size_ = bytes;
  return st;
}

void reset(RunState& state, const Compiled& k, const RunConfig& run, std::uint16_t replication) {
  std::byte* base{state.data()};
  std::memset(base, 0, k.layout.total);
  View v{base, k.layout};
  ControlBlock& c{*v.ctl};
  c.now = 0;
  c.nextBucket = run.bucketWidth;
  c.warmAt = run.warmupTicks;
  c.deadlockAt = timeInf;
  c.replication = replication;
  c.repSeed = replicationSeed(run.seed, replication);
  std::fill_n(v.timers, k.layout.timerCount, timeInf);
  for (u16 pos{}; pos < k.nNodes; ++pos)
    v.dirty[pos >> 6] |= u64{1} << (pos & 63);
  std::fill_n(v.laneTime, k.laneTotal, timeInf);
  std::fill_n(v.laneItem, k.laneTotal, emptyItem);
  std::fill_n(v.slotItem, std::size_t{k.nStations} * k.maxSlots, emptyItem);
  std::fill_n(v.outItem, k.nStations, emptyItem);
  for (u16 e{}; e < k.nStations; ++e) {
    v.slotMask[e] = k.stPadMask[e];
    v.ss[e].code = stateCode(false, false, static_cast<u8>(~k.stPadMask[e]));
  }
}

std::expected<RunResult, RunError> runReplication(const Compiled& compiled, const RunConfig& run,
                                                  RunState& state, std::uint16_t replication,
                                                  RunControl control, TimerVariant timerVariant) {
  reset(state, compiled, run, replication);
  const bool useHeap{timerVariant == TimerVariant::Heap ||
                     (timerVariant == TimerVariant::Auto &&
                      compiled.nNodes >= heapTimerThreshold)};
  Sim sim{compiled, run, state, useHeap};
  return sim.run(control);
}

} // namespace LS
