/// @file rng.ixx
/// @brief Partition `LineSimulator:rng`: the stateless counter-based
///        generator, stream keys, the normal quantile and the truncated
///        duration sampler.
/// @see Specs §8
export module LineSimulator:rng;

import std;
import :model;

export namespace LS {

/// Golden-ratio increment of the generator (Specs §8.2).
inline constexpr std::uint64_t rngGamma{0x9E3779B97F4A7C15ull};

/// @brief Mixing function M of Specs §8.2 (SplitMix64 finaliser).
/// @param[in] x any value
/// @return the mixed value
/// @note O(1), reentrant.
[[nodiscard]] constexpr std::uint64_t mix(std::uint64_t x) noexcept {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}

/// @brief Seed of one replication: `M(M(master) + (replication + 1) * gamma)`.
/// @param[in] masterSeed `run.seed`
/// @param[in] replication 0-based replication index
/// @return the replication seed
/// @note O(1), reentrant. @see Specs §8.3
[[nodiscard]] constexpr std::uint64_t replicationSeed(
    std::uint64_t masterSeed, std::uint16_t replication) noexcept {
  return mix(mix(masterSeed) + (std::uint64_t{replication} + 1) * rngGamma);
}

/// @brief Stream key `M((kind << 48) | (modelIndex << 16) | listPos)`.
/// @param[in] kind 1 = station duration entry, 2 = splitter
/// @param[in] modelIndex array position of the station or splitter
/// @param[in] listPos entry position in `ops` (0 for splitters)
/// @return the stream key
/// @note O(1), reentrant. @see Specs §8.3
[[nodiscard]] constexpr std::uint64_t streamKey(std::uint64_t kind,
                                                std::uint64_t modelIndex,
                                                std::uint64_t listPos) noexcept {
  return mix((kind << 48) | (modelIndex << 16) | listPos);
}

/// @brief Draw k of stream K in a replication with seed S, strictly inside
///        (0, 1).
/// @param[in] seed replication seed S
/// @param[in] key stream key K
/// @param[in] counter draw index k
/// @return `((x >> 11) + 0.5) * 2^-53` with `x = M(M(S ^ K) + k * gamma)`
/// @note O(1), reentrant. @see Specs §8.4
[[nodiscard]] constexpr double uniform(std::uint64_t seed, std::uint64_t key,
                                       std::uint64_t counter) noexcept {
  const std::uint64_t x{mix(mix(seed ^ key) + counter * rngGamma)};
  return (static_cast<double>(x >> 11) + 0.5) * 0x1.0p-53;
}

/// @brief Standard normal quantile z(p) (Wichura AS241, PPND16).
/// @param[in] p probability, strictly inside (0, 1)
/// @return z with Phi(z) = p, absolute error about 1e-16
/// @note O(1), reentrant. @see Specs §8.5
[[nodiscard]] double normalQuantile(double p) noexcept;

/// @brief Standard normal distribution function `0.5 erfc(-t / sqrt 2)`.
/// @param[in] t any real
/// @return Phi(t)
/// @note O(1), reentrant.
[[nodiscard]] double normalCdf(double t) noexcept;

/// Kind of a compiled duration entry.
enum class DurKind : std::uint8_t {
  Constant,    ///< sd = 0: exactly `mean`, no draw
  Normal,      ///< truncated normal
  Lognormal,   ///< truncated lognormal
  Exponential, ///< truncated exponential
};

/// Compiled parameters of one duration entry (Specs §4.8).
struct DurationParams {
  DurKind kind{DurKind::Constant}; ///< distribution kind
  std::uint32_t constVal{1};       ///< ticks, used when Constant
  double p1{};                     ///< Normal: mean; Lognormal: mu; Exp: mean
  double p2{};                     ///< Normal: sd; Lognormal: sigma
  double cdfLo{};                  ///< F(0.5)
  double cdfHi{};                  ///< F(maxDuration + 0.5)
};

/// @brief Compile one station entry into sampler parameters.
/// @param[in] dist declared distribution
/// @param[in] mean ticks, 1..maxDuration
/// @param[in] sd ticks, 0..maxDuration (ignored for Exponential)
/// @return the parameters; Constant when sd = 0 and dist is not Exponential
/// @note O(1), reentrant. @see Specs §4.8
[[nodiscard]] DurationParams makeDuration(Dist dist, std::uint32_t mean,
                                          std::uint32_t sd) noexcept;

/// @brief Sample one duration by truncated inversion.
/// @param[in] d the entry's parameters
/// @param[in] u a uniform strictly inside (0, 1)
/// @return ticks in [1, maxDuration]
/// @note O(1), reentrant. @see Specs §8.5
[[nodiscard]] std::uint32_t sampleDuration(const DurationParams& d,
                                           double u) noexcept;

/// @brief Mean of the truncated distribution (the effective mean).
/// @param[in] d the entry's parameters
/// @return ticks; `constVal` for Constant
/// @note O(1), reentrant. @see Specs §8.5
[[nodiscard]] double effectiveMean(const DurationParams& d) noexcept;

} // namespace LS
