/// @file parser.ixx
/// @brief Module `srv.parser`: JSON text to `LS::Model` (syntax and structure
///        phases) and every JSON body the server writes.
/// @see Specs §3, §12
export module srv.parser;

import srv.diagnostics;
import LineSimulator;
import std;

export namespace Srv {

/// @brief Parse a request body into a `Model`.
/// @details Runs the syntax phase (one `malformed_json` issue on failure) and
///          the structure phase (every structural issue of the document, in
///          schema order). Defaults of §3.7 are applied, so the `Model` is
///          fully explicit.
/// @param[in] body request text, UTF-8
/// @return the `Model`, or a `ParseFailure` whose kind is `Malformed` for a
///         syntax error or number overflow, `Invalid` for any of
///         `unsupported_version`, `unknown_key`, `missing_key`, `wrong_type`,
///         `out_of_range`, `bad_id`, `bad_enum`, `too_few`, `too_many`,
///         `duplicate_entry`
/// @note O(size of body), reentrant. @see Specs §3.3, §3.4, §3.5
[[nodiscard]] std::expected<LS::Model, ParseFailure>
parseRequest(std::string_view body);

/// @brief Write the 400 or 422 error body for a rejected submission.
/// @param[in] failure the failure
/// @return `{"error":"malformed_json"|"invalid_document","truncated"?,"issues":[...]}`
/// @note reentrant. @see Specs §3.2
[[nodiscard]] std::string errorBody(const ParseFailure& failure);

/// @brief Write a plain error body.
/// @param[in] code error code, for example `busy`
/// @param[in] message optional text; omitted when empty
/// @return `{"error":code,"message"?:message}`
/// @note reentrant. @see Specs §12.1
[[nodiscard]] std::string simpleErrorBody(std::string_view code,
                                          std::string_view message = {});

/// @brief Write the 202 body of an accepted submission.
/// @param[in] warnings compile warnings
/// @return `{"state":"running","warnings":[...]}`
/// @note reentrant. @see Specs §3.2, §4.10
[[nodiscard]] std::string acceptedBody(std::span<const LS::Warning> warnings);

/// Report detail levels (Specs §12.1).
enum class Detail : std::uint8_t { Summary, Full };

/// @brief Parse the `detail` query value; empty means `summary`.
/// @return the level, or empty for an unknown value (400 `bad_request`)
[[nodiscard]] std::optional<Detail> parseDetail(std::string_view text) noexcept;

/// @brief Write the status body `{state, repsDone, repsTotal, fraction, message?}`.
/// @note reentrant. @see Specs §12.2
[[nodiscard]] std::string statusToJson(const LS::JobStatus& status);

/// @brief Write the 409 `not_finished` body, which carries the status.
/// @note reentrant. @see Specs §12.1
[[nodiscard]] std::string notFinishedBody(const LS::JobStatus& status);

/// @brief Write a report.
/// @param[in] report the report of a completed job
/// @param[in] detail `Summary` omits `series` and `replications` and caps the
///            ranking at 20 entries
/// @return the JSON text; numbers rounded to 6 decimals
/// @note O(size of the output), reentrant. @see Specs §12.3 to §12.7
[[nodiscard]] std::string reportToJson(const LS::Report& report, Detail detail);

} // namespace Srv
