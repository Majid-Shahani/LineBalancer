add_executable(tests)

set_target_properties(tests
  PROPERTIES
    CXX_MODULE_STD ON
)

target_compile_definitions(tests
  PRIVATE
    ${b_platform}
    ${b_arch}
    LB_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
)

# srv.parser is compiled into the tests as well, because the server
# executable cannot be linked into them (Specs §2.4 rule 2).
target_sources(tests
  PRIVATE
    FILE_SET CXX_MODULES
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../server/src
    FILES
      ${CMAKE_CURRENT_SOURCE_DIR}/../server/src/parser.ixx
      ${CMAKE_CURRENT_SOURCE_DIR}/../server/src/diagnostics.ixx

    FILE_SET SOURCES
    BASE_DIRS src ${CMAKE_CURRENT_SOURCE_DIR}/../server/src
    FILES
      src/test.cpp
      src/simulatorTests.cpp
      src/serverTests.cpp
      src/compileTests.cpp
      src/engineTests.cpp
      src/statisticsTests.cpp
      src/runnerTests.cpp
      src/differentialTests.cpp
      src/contractTests.cpp
      src/benchTests.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/../server/src/parser.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/../server/src/reportJson.cpp
)

target_link_libraries(tests
  PRIVATE
    simulator
    nlohmann_json_modules
    GTest::gmock
)

include(GoogleTest)
gtest_discover_tests(tests DISCOVERY_MODE PRE_TEST)
