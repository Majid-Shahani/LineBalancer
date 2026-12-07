/// @file testSupport.hpp
/// @brief Shared helpers for the tests: fixtures and model builders.
#pragma once

#include <gmock/gmock.h>

#include <fstream>
#include <iterator>
#include <string>

namespace lbtest {

/// Read a whole file.
inline std::string readFile(const std::string& path) {
  std::ifstream in{path, std::ios::binary};
  return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// Path of a fixture under tests/data.
inline std::string dataPath(const std::string& rel) {
  return std::string{LB_TEST_DATA_DIR} + "/" + rel;
}

} // namespace lbtest
