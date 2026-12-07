add_library(simulator)
set_target_properties(simulator
  PROPERTIES
    CXX_MODULE_STD ON
)

target_compile_definitions(simulator
  PRIVATE
    ${b_platform}
    ${b_arch}
)

target_link_libraries(simulator
  PUBLIC
    $<$<CXX_COMPILER_ID:GNU>:stdc++exp>
)

target_sources(simulator
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS include
    FILES
      include/core.ixx
      include/model.ixx
      include/diagnostics.ixx
      include/rng.ixx
      include/compile.ixx
      include/engine.ixx
      include/stats.ixx
      include/diagnosis.ixx
      include/report.ixx
      include/runner.ixx
  PRIVATE
    FILE_SET SOURCES
    BASE_DIRS src
    FILES
      src/core.cpp
      src/diagnostics.cpp
      src/rng.cpp
      src/compile.cpp
      src/engine.cpp
      src/stats.cpp
      src/diagnosis.cpp
      src/report.cpp
      src/runner.cpp
)

install(TARGETS
  simulator
  EXPORT LineBalancerTargets
  FILE_SET HEADERS
  FILE_SET CXX_MODULES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
