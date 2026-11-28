include(FetchContent)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

file(GLOB MINICOL_UNIT_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/*.cpp)
file(GLOB MINICOL_INTEGRATION_TEST_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/integration/*.cpp)

function(minicol_add_test_target name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE minicol_core GTest::gtest_main)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(${name} PRIVATE
    MINICOL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
  if(TARGET minicol)
    target_compile_definitions(${name} PRIVATE MINICOL_CLI_PATH="$<TARGET_FILE:minicol>")
  endif()
  gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST)
endfunction()

if(MINICOL_UNIT_TEST_SOURCES)
  minicol_add_test_target(minicol_unit_tests ${MINICOL_UNIT_TEST_SOURCES})
endif()
if(MINICOL_INTEGRATION_TEST_SOURCES)
  minicol_add_test_target(minicol_integration_tests ${MINICOL_INTEGRATION_TEST_SOURCES})
  if(TARGET minicol)
    add_dependencies(minicol_integration_tests minicol)
  endif()
endif()
