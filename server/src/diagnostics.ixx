/// @file diagnostics.ixx
/// @brief Module `srv.diagnostics`: the HTTP error kind that wraps
///        `LS::Diagnostics`.
/// @see Specs §2.7, §3.2
export module srv.diagnostics;

import LineSimulator;
import std;

export namespace Srv {

/// Whether a rejected body was not JSON at all or JSON that breaks the schema.
enum class JSONError : std::uint8_t {
  Malformed, ///< syntax error or number overflow (HTTP 400)
  Invalid,   ///< structural or semantic issues (HTTP 422)
};

/// A rejected submission: its kind and its issues.
struct ParseFailure {
  JSONError kind{JSONError::Invalid}; ///< HTTP kind
  LS::Diagnostics diagnostics;        ///< at most `LS::maxIssues` issues
};

/// @brief Return the HTTP status for a failure kind.
/// @param[in] kind the failure kind
/// @return 400 for Malformed, 422 for Invalid
/// @note O(1), reentrant. @see Specs §3.2
[[nodiscard]] constexpr int httpStatus(JSONError kind) noexcept {
  return kind == JSONError::Malformed ? 400 : 422;
}

} // namespace Srv
