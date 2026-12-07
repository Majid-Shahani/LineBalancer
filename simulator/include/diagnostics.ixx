/// @file diagnostics.ixx
/// @brief Partition `LineSimulator:diagnostics`: issue and warning codes,
///        `Issue`, `Diagnostics` and `Warning`.
/// @see Specs §3.4, §4.10, Appendix A
export module LineSimulator:diagnostics;

import std;
import :model;

export namespace LS {

/// Every error code that stops a submission (Appendix A).
enum class IssueCode : std::uint8_t {
  MalformedJson,            ///< not JSON, or number overflow
  UnsupportedVersion,       ///< `version` is not 2
  UnknownKey,               ///< key not in the schema
  MissingKey,               ///< required key absent
  WrongType,                ///< wrong JSON type or non-integer number
  OutOfRange,               ///< integer outside the field's range
  BadId,                    ///< id does not match the pattern
  BadEnum,                  ///< value not in the enumeration
  TooFew,                   ///< array or total below its minimum
  TooMany,                  ///< array or total above its maximum
  DuplicateEntry,           ///< repeated value in a unique array
  DuplicateId,              ///< id repeated within a namespace
  UnknownReference,         ///< id names nothing
  WrongKindReference,       ///< id has a kind not allowed there
  BeltSelfLoop,             ///< belt `from` equals `to`
  BeltClaimedTwice,         ///< belt claimed twice as output or input
  BeltNotListedByProducer,  ///< producer does not list the belt
  BeltNotListedByConsumer,  ///< consumer does not list the belt
  BeltEndpointMismatch,     ///< belt and node disagree
  GraphCycle,               ///< wiring contains a cycle
  UnknownItem,              ///< item id names nothing
  UnknownTag,               ///< tag not declared on that item
  UnknownOperation,         ///< operation id names nothing
  TransformSameType,        ///< transform output equals its input type
  SinkMismatch,             ///< sinks differ in requirement
  RecipeTypeMismatch,       ///< operation type differs from current type
  RecipeUnsatisfiable,      ///< needs a tag after a transform
  TooManySlots,             ///< more than 8 slots
  TooManyStates,            ///< more than 4096 states
  UnroutableState,          ///< a state reaches a consumer that cannot use it
  SlotUnsatisfiable,        ///< no input belt can supply a slot
  SinkUnreachable,          ///< no final state reaches any sink
  WarmupTooLong,            ///< warm-up above half the horizon
};

/// Number of issue codes.
inline constexpr std::size_t issueCodeCount{
    static_cast<std::size_t>(IssueCode::WarmupTooLong) + 1};

/// Warning codes (do not stop a submission, Specs §4.10).
enum class WarningCode : std::uint8_t {
  MeanShift,    ///< truncation moved the mean by more than 1%
  HighCvNormal, ///< Normal entry with sd > 0.3 x mean
};

/// Number of warning codes.
inline constexpr std::size_t warningCodeCount{2};

/// @brief Return the JSON spelling of an issue code, for example
///        `unknown_key`.
/// @param[in] c the code
/// @return a static string
/// @note O(1), reentrant. @see Specs Appendix A
[[nodiscard]] std::string_view codeName(IssueCode c) noexcept;

/// @brief Return the JSON spelling of a warning code.
/// @param[in] c the code
/// @return a static string
/// @note O(1), reentrant. @see Specs §4.10
[[nodiscard]] std::string_view codeName(WarningCode c) noexcept;

/// @brief Return every issue code, in declaration order.
/// @return a static span of all codes
/// @note O(1), reentrant. @see Specs §13.5 (meta-test)
[[nodiscard]] std::span<const IssueCode> allIssueCodes() noexcept;

/// @brief Return every warning code, in declaration order.
/// @return a static span of all codes
/// @note O(1), reentrant.
[[nodiscard]] std::span<const WarningCode> allWarningCodes() noexcept;

/// Position of a syntax error in the request text.
struct ErrorPos {
  std::uint64_t offset{}; ///< bytes from the start
  std::uint64_t line{1};  ///< 1-based line
  std::uint64_t column{1}; ///< 1-based column
};

/// One problem with a submitted document.
struct Issue {
  IssueCode code{};            ///< machine-readable code
  std::string path;            ///< JSON Pointer (array indices, not ids)
  std::string message;         ///< human-readable text
  std::optional<ErrorPos> pos; ///< only for `malformed_json`
};

/// A bounded list of issues (at most `maxIssues`).
struct Diagnostics {
  std::vector<Issue> issues; ///< in deterministic order
  bool truncated{false};     ///< more than `maxIssues` occurred

  /// @brief Append an issue, or set `truncated` when full.
  /// @param[in] code the code
  /// @param[in] path JSON Pointer
  /// @param[in] message text
  /// @param[in] pos syntax position, if any
  /// @note amortised O(1), not thread-safe.
  void add(IssueCode code, std::string path, std::string message,
           std::optional<ErrorPos> pos = {});

  /// @brief Return true when no issue was added.
  [[nodiscard]] bool empty() const noexcept { return issues.empty(); }
};

/// One non-fatal finding of compile.
struct Warning {
  WarningCode code{}; ///< machine-readable code
  std::string path;   ///< JSON Pointer
  std::string message; ///< human-readable text, both values included
};

} // namespace LS
