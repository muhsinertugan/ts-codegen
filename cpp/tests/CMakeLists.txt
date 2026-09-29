# ---------------------------------------------------------------------------
# GoogleTest harness for the foundation. Fetched at configure time so the
# project builds in isolation (no global install needed).
# ---------------------------------------------------------------------------
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(foundation_tests
  test_models.cpp
  test_generator.cpp
  test_json.cpp)

target_link_libraries(foundation_tests PRIVATE foundation codegen_lib GTest::gtest_main)
target_compile_features(foundation_tests PRIVATE cxx_std_17)

include(GoogleTest)
gtest_discover_tests(foundation_tests)
