/// @file core.ixx
/// @brief Primary interface of module `LineSimulator`; re-exports every
///        partition so users write `import LineSimulator;`.
/// @see Specs §2.6
export module LineSimulator;

export import :model;
export import :diagnostics;
export import :rng;
export import :compile;
export import :engine;
export import :stats;
export import :diagnosis;
export import :report;
export import :runner;
