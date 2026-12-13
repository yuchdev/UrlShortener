cmake_minimum_required(VERSION 3.25)

# ---- vcpkg toolchain selection (Windows only) ----
if(WIN32)
  if(NOT CMAKE_TOOLCHAIN_FILE AND NOT DEFINED ENV{VCPKG_ROOT})
    message(FATAL_ERROR "Neither CMAKE_TOOLCHAIN_FILE nor VCPKG_ROOT environment variable is set. "
                        "Please provide an absolute path to the vcpkg toolchain file using "
                        "-DCMAKE_TOOLCHAIN_FILE=... or set the VCPKG_ROOT environment variable.")
  endif()

  if(NOT CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VCPKG_ROOT})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "vcpkg toolchain file")
  endif()
endif()

include(cmake/prelude.cmake)

project(
    url_shortener
    VERSION 1.0.0
    DESCRIPTION "HTTPS URL Shortener Server"
    HOMEPAGE_URL "https://github.com/yuchdev/UrlShortener"
    LANGUAGES CXX
)

include(cmake/project-is-top-level.cmake)
include(cmake/variables.cmake)

set(CMAKE_CXX_STANDARD 17)

# ---- Dependencies (Ubuntu system packages) ----
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 NEW)
endif()
find_package(Boost 1.74 REQUIRED COMPONENTS system program_options unit_test_framework)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_package(yaml-cpp CONFIG QUIET)
if(NOT yaml-cpp_FOUND)
  include(FetchContent)
  FetchContent_Declare(
      yaml-cpp
      GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
      GIT_TAG yaml-cpp-0.9.0
  )
  FetchContent_MakeAvailable(yaml-cpp)
endif()
find_package(hiredis CONFIG QUIET)
if(hiredis_FOUND)
  set(HIREDIS_LIB hiredis::hiredis)
else()
  find_library(HIREDIS_LIB hiredis)
  if(NOT HIREDIS_LIB)
    include(FetchContent)
    FetchContent_Declare(
        hiredis
        GIT_REPOSITORY https://github.com/redis/hiredis.git
        GIT_TAG v1.5.0
    )
    FetchContent_MakeAvailable(hiredis)
    set(HIREDIS_LIB hiredis)
  endif()
endif()
# ---- MSVC compile flags (must precede FetchSOCI so /FS reaches soci_core targets) ----
# /FS  - Force Synchronous PDB Writes: prevents C1041 when MSBuild compiles
#         multiple translation units of soci_core in parallel on the same .pdb file.
# /bigobj - required for Boost headers that exceed the default 65535 section limit.
if(MSVC)
    add_compile_options(/FS /bigobj)
    add_compile_definitions(
        _WIN32_WINNT=0x0A00
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
endif()

include(cmake/FetchSOCI.cmake)
fetch_soci_sqlite_and_postgres()

# ---- Terminal UI (optional, FTXUI) ----
# Default ON (decision-log Q11 / ADR 0003 Decision 1). When ON, FTXUI is
# fetched and the two TUI libraries are built; when OFF, no FTXUI is fetched and
# nothing under src/tui/ is compiled. The option is declared before
# sources.cmake because the TUI source lists are guarded by it there.
option(URLSHORTENER_ENABLE_TUI "Build the terminal UI (FTXUI)" ON)

# ---- Declare executable ----
include(sources.cmake)

add_executable(url_shortener ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
add_executable(url_shortener::exe ALIAS url_shortener)

set_property(TARGET url_shortener PROPERTY OUTPUT_NAME url_shortener)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

target_compile_features(url_shortener PRIVATE cxx_std_17)
target_include_directories(url_shortener
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(url_shortener
    PRIVATE
        url_shortener_common
        OpenSSL::SSL
)

# ---- Tests ----
include(CTest)
  # ---- Core basic unit tests: standalone executables ----

  # ---- App-layer unit tests (LinkCommandService + serializers) ----

  add_library(url_shortener_common STATIC ${COMMON_CPP_SOURCES})
  target_compile_features(url_shortener_common PRIVATE cxx_std_17)
  target_include_directories(url_shortener_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(url_shortener_common
    PUBLIC
        Boost::system
        Boost::program_options
        OpenSSL::SSL
        OpenSSL::Crypto
        Threads::Threads
        SOCI::soci_core
        SOCI::soci_sqlite3
        SOCI::soci_postgresql
        ${HIREDIS_LIB}
        yaml-cpp::yaml-cpp
  )
  # Forward the CMake project version to C++ so `system.info` can report it
  # without a hard-coded literal (Task 03.0 subtask 17). PUBLIC so every target
  # linking url_shortener_common sees the same definition.
  target_compile_definitions(url_shortener_common
      PUBLIC URL_SHORTENER_VERSION="${PROJECT_VERSION}")

  # ---- Terminal UI libraries (Task 06.0 subtask 01) ----
  # Built only when URLSHORTENER_ENABLE_TUI is ON. Two STATIC libraries keep the
  # FTXUI dependency isolated: the model library is FTXUI-free so its tests run
  # even where the render library is troublesome (ADR 0003 rule 6), and FTXUI
  # never leaks into url_shortener_common or any non-TUI target.
  if(URLSHORTENER_ENABLE_TUI)
    include(cmake/FetchFTXUI.cmake)
    fetch_ftxui()

    add_library(url_shortener_tui_model STATIC ${TUI_MODEL_CPP_SOURCES})
    target_compile_features(url_shortener_tui_model PRIVATE cxx_std_17)
    target_include_directories(url_shortener_tui_model PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(url_shortener_tui_model PUBLIC url_shortener_common)

    add_library(url_shortener_tui STATIC ${TUI_UI_CPP_SOURCES})
    target_compile_features(url_shortener_tui PRIVATE cxx_std_17)
    target_include_directories(url_shortener_tui PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(url_shortener_tui PUBLIC
        url_shortener_tui_model
        ftxui::component
        ftxui::dom
        ftxui::screen)

    target_compile_definitions(url_shortener PRIVATE URLSHORTENER_WITH_TUI=1)
    target_link_libraries(url_shortener PRIVATE url_shortener_tui)
  else()
    target_compile_definitions(url_shortener PRIVATE URLSHORTENER_WITH_TUI=0)
  endif()

  add_executable(route_registry_dump
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/route_registry_dump.cpp
  )
  target_compile_features(route_registry_dump PRIVATE cxx_std_17)
  target_include_directories(route_registry_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(route_registry_dump PRIVATE url_shortener_common)

  add_executable(command_catalog_dump
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/command_catalog_dump.cpp
  )
  target_compile_features(command_catalog_dump PRIVATE cxx_std_17)
  target_include_directories(command_catalog_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(command_catalog_dump PRIVATE url_shortener_common)

  if(BUILD_TESTING)

  # ---- Sanitizer-aware test TIMEOUT scaling (milestone 0006 follow-up) ------
  # A ThreadSanitizer/AddressSanitizer build runs every binary several times
  # slower, so the conformance Python harnesses (conformance_10/11/13/14) and
  # other spawned-process tests time out before completing legitimate work. We
  # detect the sanitizer flags, derive a default multiplier, and both (a)
  # multiply each CTest TIMEOUT property by it and (b) export it as
  # URLSHORTENER_TEST_TIMEOUT_SCALE so Python harnesses widen their own
  # hard-coded subprocess/socket deadlines in lockstep. A normal build has
  # scale 1 and is byte-for-byte unchanged. The cache entry lets a maintainer
  # override the factor (e.g. a very slow CI runner) without editing this file.
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=[^ ]*(thread|address|memory)")
    set(_us_default_timeout_scale 5)
  else()
    set(_us_default_timeout_scale 1)
  endif()
  set(URLSHORTENER_TEST_TIMEOUT_SCALE "${_us_default_timeout_scale}"
      CACHE STRING
      "Integer multiplier applied to every CTest TIMEOUT and exported to Python \
test harnesses as URLSHORTENER_TEST_TIMEOUT_SCALE; defaults to 5 under a \
sanitizer build and 1 otherwise.")

  # Set OUT_VAR to BASE_SECONDS multiplied by URLSHORTENER_TEST_TIMEOUT_SCALE.
  function(us_scaled_timeout out_var base_seconds)
    math(EXPR _scaled "${base_seconds} * ${URLSHORTENER_TEST_TIMEOUT_SCALE}")
    set(${out_var} "${_scaled}" PARENT_SCOPE)
  endfunction()

  foreach(unit_src IN LISTS ALL_UNIT_SOURCES)
    get_filename_component(unit_name ${unit_src} NAME_WE)
    add_executable(${unit_name}
        ${CMAKE_CURRENT_SOURCE_DIR}/${unit_src}
    )
    target_compile_features(${unit_name} PRIVATE cxx_std_17)
    target_include_directories(${unit_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(${unit_name}
      PRIVATE
        url_shortener_common
        Boost::unit_test_framework
    )
    add_test(NAME ${unit_name} COMMAND ${unit_name})
    set_tests_properties(${unit_name} PROPERTIES LABELS "unit")
  endforeach()

  # The direct-write guard in this test scans src/http and src/cli from the
  # source tree, so it needs the project root at compile time.
  target_compile_definitions(31_link_handlers_through_backend
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

  # Helper macro to register C++ tests with unique target names (parent_dir__filename)
  # and the appropriate CTest label so suites can be run independently.
  macro(register_labeled_cpp_tests src_list label)
    foreach(cpp_test_src IN LISTS ${src_list})
      get_filename_component(cpp_test_name   ${cpp_test_src} NAME_WE)
      get_filename_component(cpp_test_dir    ${cpp_test_src} DIRECTORY)
      get_filename_component(cpp_test_parent ${cpp_test_dir} NAME)
      set(cpp_test_target "${cpp_test_parent}__${cpp_test_name}")
      add_executable(${cpp_test_target}
          ${CMAKE_CURRENT_SOURCE_DIR}/${cpp_test_src}
      )
      target_compile_features(${cpp_test_target} PRIVATE cxx_std_17)
      target_include_directories(${cpp_test_target} PRIVATE
          ${CMAKE_CURRENT_SOURCE_DIR}/include
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/contract/metadata
      )
      target_link_libraries(${cpp_test_target}
        PRIVATE
          url_shortener_common
          Boost::unit_test_framework
      )
      add_test(NAME ${cpp_test_target} COMMAND ${cpp_test_target})
      set_tests_properties(${cpp_test_target} PROPERTIES LABELS "${label}")
    endforeach()
  endmacro()

  # Register TUI tests (Task 06.0 subtask 01). Modelled on
  # register_labeled_cpp_tests but links a TUI library (model or render) instead
  # of url_shortener_common - the existing macro links only the common lib, so
  # it cannot drive FTXUI-backed render tests. Each test also gets TUI_GOLDEN_DIR
  # so golden.hpp can resolve the golden folder, and the shared render/golden
  # helpers under tests/unit/tui/support on its include path. Target names follow
  # the repo <parent_dir>__<stem> rule (e.g. tui__01_render_harness_selftest).
  macro(register_tui_tests src_list link_lib)
    foreach(tui_test_src IN LISTS ${src_list})
      get_filename_component(tui_test_name   ${tui_test_src} NAME_WE)
      get_filename_component(tui_test_dir    ${tui_test_src} DIRECTORY)
      get_filename_component(tui_test_parent ${tui_test_dir} NAME)
      set(tui_test_target "${tui_test_parent}__${tui_test_name}")
      add_executable(${tui_test_target}
          ${CMAKE_CURRENT_SOURCE_DIR}/${tui_test_src}
      )
      target_compile_features(${tui_test_target} PRIVATE cxx_std_17)
      target_include_directories(${tui_test_target} PRIVATE
          ${CMAKE_CURRENT_SOURCE_DIR}/include
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/tui/support
      )
      target_link_libraries(${tui_test_target}
        PRIVATE
          ${link_lib}
          Boost::unit_test_framework
      )
      target_compile_definitions(${tui_test_target} PRIVATE
          TUI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/tui/golden")
      add_test(NAME ${tui_test_target} COMMAND ${tui_test_target})
      set_tests_properties(${tui_test_target} PROPERTIES LABELS "unit")
    endforeach()
  endmacro()

  if(URLSHORTENER_ENABLE_TUI)
    register_tui_tests(TUI_MODEL_UNIT_SOURCES  url_shortener_tui_model)
    register_tui_tests(TUI_RENDER_UNIT_SOURCES url_shortener_tui)

    # The include-boundary test (subtask 02) scans src/tui and
    # include/url_shortener/tui from the source tree, so it needs the project
    # root at compile time.
    if(TARGET tui__02_include_boundary_test)
      target_compile_definitions(tui__02_include_boundary_test
          PRIVATE URLSHORTENER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
  endif()

  register_labeled_cpp_tests(SECURITY_UNIT_SOURCES           "unit")
  register_labeled_cpp_tests(ADMIN_UNIT_SOURCES             "unit")
  register_labeled_cpp_tests(ADMIN_INTEGRATION_SOURCES      "integration")
  register_labeled_cpp_tests(TRACKING_INTEGRATION_SOURCES   "integration")
  register_labeled_cpp_tests(ADMIN_CONTRACT_SOURCES        "contract")

  # Fingerprint module unit tests (Task 06.0 subtasks 01-02). A dedicated loop
  # (not register_labeled_cpp_tests) so each test links the test-only
  # FixtureFingerprintProClient support TU and gets the fingerprint fixtures
  # directory as a compile definition. Target names follow fingerprint__<stem>.
  foreach(fp_test_src IN LISTS FINGERPRINT_UNIT_SOURCES)
    get_filename_component(fp_test_name ${fp_test_src} NAME_WE)
    set(fp_test_target "fingerprint__${fp_test_name}")
    add_executable(${fp_test_target}
        ${CMAKE_CURRENT_SOURCE_DIR}/${fp_test_src}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fingerprint/support/fixture_fingerprint_pro_client.cpp
    )
    target_compile_features(${fp_test_target} PRIVATE cxx_std_17)
    target_include_directories(${fp_test_target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/fingerprint
    )
    target_compile_definitions(${fp_test_target} PRIVATE
        FINGERPRINT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/fingerprints")
    target_link_libraries(${fp_test_target}
      PRIVATE
        url_shortener_common
        Boost::unit_test_framework
    )
    add_test(NAME ${fp_test_target} COMMAND ${fp_test_target})
    set_tests_properties(${fp_test_target} PROPERTIES LABELS "unit")
  endforeach()
  # The Fingerprint-Pro no-egress guard scans src/fingerprint and
  # include/url_shortener/fingerprint from the project tree, so it needs the
  # source root at compile time (T-216).
  if(TARGET fingerprint__06_fingerprint_pro_no_egress_test)
    target_compile_definitions(fingerprint__06_fingerprint_pro_no_egress_test
        PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  # The static-assets traversal/symlink corpus test writes a temporary asset
  # tree under the build directory, so it needs a writable scratch path.
  if(TARGET admin__03_admin_static_assets_test)
    target_compile_definitions(admin__03_admin_static_assets_test
        PRIVATE ADMIN_TEST_SCRATCH_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  # The no-admin-listener structural guard scans entry-point sources from the
  # project tree, so it needs the source root at compile time.
  if(TARGET admin__09_admin_no_listener_in_local_modes_test)
    target_compile_definitions(admin__09_admin_no_listener_in_local_modes_test
        PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  # The tracking force-off gate test scans src/main.cpp from the project tree, so
  # it needs the source root at compile time.
  if(TARGET admin__42_tracking_gating_startup_test)
    target_compile_definitions(admin__42_tracking_gating_startup_test
        PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  # The redirect/tracking isolation guard scans the redirect and tracking
  # handler sources from the project tree, so it needs the source root at
  # compile time (T-218).
  if(TARGET tracking__03_redirect_tracking_isolation_test)
    target_compile_definitions(tracking__03_redirect_tracking_isolation_test
        PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  register_labeled_cpp_tests(COMMANDS_UNIT_SOURCES       "unit")
  target_compile_definitions(commands__12_catalog_drift
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(commands__14_include_hygiene
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(commands__79_no_http_server_in_local_modes_test
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(commands__80_redirect_isolation_test
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  register_labeled_cpp_tests(CLI_UNIT_SOURCES            "unit")
  register_labeled_cpp_tests(CORE_UNIT_SOURCES           "unit")
  register_labeled_cpp_tests(LISTING_UNIT_SOURCES        "unit")
  register_labeled_cpp_tests(INMEMORY_UNIT_SOURCES       "unit")
  register_labeled_cpp_tests(SQL_FOUNDATION_UNIT_SOURCES "unit")
  register_labeled_cpp_tests(SQLITE_UNIT_SOURCES         "unit")
  register_labeled_cpp_tests(PSQL_UNIT_SOURCES           "unit")
  register_labeled_cpp_tests(RATELIMITER_UNIT_SOURCES    "unit")
  register_labeled_cpp_tests(REDIS_UNIT_SOURCES          "unit")
  register_labeled_cpp_tests(OBSERVABILITY_UNIT_SOURCES  "unit")
  register_labeled_cpp_tests(DOCS_UNIT_SOURCES           "unit")
  target_compile_definitions(docs__01_configuration_examples_match_parser
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(docs__03_command_catalog_matches_registry
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(docs__04_command_route_table_consistency
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(docs__05_api_reference_matches_registry
      PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  # Authoritative drift check: run the REAL route_registry_dump generator (in
  # ALL, so a default build produces it) and byte-compare its output against the
  # committed docs/api/README.md. docs__05 stays as a fast in-process renderer.
  add_test(
    NAME docs__06_api_reference_matches_generator
    COMMAND ${CMAKE_COMMAND}
      -DTOOL=$<TARGET_FILE:route_registry_dump>
      -DDOC=${CMAKE_CURRENT_SOURCE_DIR}/docs/api/README.md
      -DOUT=${CMAKE_CURRENT_BINARY_DIR}/api_reference_generated.md
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/docs/compare_generated_doc.cmake
  )
  set_tests_properties(docs__06_api_reference_matches_generator
      PROPERTIES LABELS "unit")
  # Check the documented .clang-format and .clang-tidy settings against the
  # configuration files, without requiring LLVM or the absent plugin.
  add_test(
    NAME docs__07_clang_tooling_doc_matches_configs
    COMMAND ${Python3_EXECUTABLE} -I
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/docs/07_clang_tooling_doc_matches_configs.py
  )
  set_tests_properties(docs__07_clang_tooling_doc_matches_configs
      PROPERTIES LABELS "unit")
  add_test(
    NAME docs__08_clang_tooling_drift_checker_test
    COMMAND ${Python3_EXECUTABLE} -I
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/docs/08_clang_tooling_drift_checker_test.py
  )
  set_tests_properties(docs__08_clang_tooling_drift_checker_test
      PROPERTIES LABELS "unit")
  register_labeled_cpp_tests(ANALYTICS_UNIT_SOURCES      "unit")
  register_labeled_cpp_tests(ANALYTICS_INTEGRATION_SOURCES "integration")
  register_labeled_cpp_tests(CONTRACT_METADATA_SOURCES   "contract")
  register_labeled_cpp_tests(STORAGE_INTEGRATION_SOURCES "integration")
  register_labeled_cpp_tests(SQLITE_INTEGRATION_SOURCES  "integration")
  register_labeled_cpp_tests(PSQL_INTEGRATION_SOURCES    "integration")
  register_labeled_cpp_tests(REDIS_INTEGRATION_SOURCES   "integration")

  # ---- Perf benchmarks (Task 07.0 subtask 30; label "perf") ----
  # Advisory timing/throughput benchmarks. One naming scheme only: the generic
  # macro names targets <parent_dir>__<stem> (analytics__..., and redirect__...
  # after subtask 32) - no perf__ prefix. The follow-up loop marks each test
  # RUN_SERIAL so parallel ctest -j cannot skew timing, and TIMEOUT 300 bounds a
  # hung benchmark. The "perf" label is intentionally absent from the
  # -L "unit|contract|integration|e2e" union, so default developer runs (and the
  # Stop-hook unit gate) never execute these.
  register_labeled_cpp_tests(PERF_SOURCES "perf")
  foreach(perf_src IN LISTS PERF_SOURCES)
    get_filename_component(perf_stem   ${perf_src} NAME_WE)
    get_filename_component(perf_dir    ${perf_src} DIRECTORY)
    get_filename_component(perf_parent ${perf_dir} NAME)
    us_scaled_timeout(_perf_timeout 300)
    set_tests_properties(${perf_parent}__${perf_stem} PROPERTIES
        RUN_SERIAL TRUE
        TIMEOUT ${_perf_timeout}
    )
  endforeach()

  # Subtask 32: the redirect fast-path guard locates its checked-in baseline at
  # build time (no runtime path discovery), so the committed baseline.json is
  # the single source of truth the guard compares against.
  if(TARGET redirect__redirect_fast_path_guard)
    target_compile_definitions(redirect__redirect_fast_path_guard PRIVATE
        PERF_BASELINE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/perf/redirect/baseline.json")
  endif()

  # ---- App-layer unit tests: dedicated loop with tests/unit/app include dir ----
  # These tests use AppTestFakes.hpp from tests/unit/app/, so the test directory
  # must be on the include path (the generic macro uses tests/contract/metadata).
  foreach(app_unit_src IN LISTS APP_UNIT_SOURCES)
    get_filename_component(app_test_name   ${app_unit_src} NAME_WE)
    set(app_test_target "app__${app_test_name}")
    add_executable(${app_test_target}
        ${CMAKE_CURRENT_SOURCE_DIR}/${app_unit_src}
    )
    target_compile_features(${app_test_target} PRIVATE cxx_std_17)
    target_include_directories(${app_test_target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/app
    )
    target_link_libraries(${app_test_target}
      PRIVATE
        url_shortener_common
        Boost::unit_test_framework
    )
    add_test(NAME ${app_test_target} COMMAND ${app_test_target})
    set_tests_properties(${app_test_target} PROPERTIES LABELS "unit")
  endforeach()

  # ---- Core integration tests: standalone executables (Python scripts) ----

  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/cli_parser_test/cli_parser_test.cpp)
    add_executable(cli_parser_test
        ${CMAKE_CURRENT_SOURCE_DIR}/test/cli_parser_test/cli_parser_test.cpp
    )
    target_compile_features(cli_parser_test PRIVATE cxx_std_17)
    target_include_directories(cli_parser_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(cli_parser_test
      PRIVATE
        Boost::system
        Boost::program_options
        Boost::unit_test_framework
        OpenSSL::SSL
        OpenSSL::Crypto
        Threads::Threads
    )
    add_test(NAME cli_parser_test COMMAND cli_parser_test)
    set_tests_properties(cli_parser_test PROPERTIES LABELS "unit")
  endif()

  # ---- Stage 1 integration tests: 8 standalone executables (Python scripts) ----

  # ---- CLI integration tests (spawn binary in one-shot CLI mode) ----

  us_scaled_timeout(_integration_timeout 600)
  foreach(integration_src IN LISTS ALL_INTEGRATION_SOURCES)
    get_filename_component(integration_name ${integration_src} NAME_WE)
    add_test(
      NAME ${integration_name}
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/${integration_src}
    )
    set_tests_properties(${integration_name} PROPERTIES
      ENVIRONMENT
        "SIMPLE_HTTP_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_CMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE};URLSHORTENER_CTEST_CONFIG=$<CONFIG>;URLSHORTENER_VCPKG_INSTALLED_DIR=${VCPKG_INSTALLED_DIR};URLSHORTENER_VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET};URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
      TIMEOUT ${_integration_timeout}
      LABELS "integration"
    )
  endforeach()

  # ---- CLI integration tests (one-shot CLI mode; no server port needed) ----
  us_scaled_timeout(_cli_timeout 60)
  foreach(cli_src IN LISTS CLI_INTEGRATION_SOURCES)
    get_filename_component(cli_test_name ${cli_src} NAME_WE)
    add_test(
      NAME cli_${cli_test_name}
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/${cli_src}
    )
    set_tests_properties(cli_${cli_test_name} PROPERTIES
      ENVIRONMENT
        "SIMPLE_HTTP_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
      TIMEOUT ${_cli_timeout}
      LABELS "integration"
    )
  endforeach()

  # Shared directory every conformance runner writes its per-transport summary
  # JSON into (URLSHORTENER_CONFORMANCE_OUT), so a local `ctest -L conformance`
  # populates the coverage gate's --report matrix exactly like CI. Created at
  # configure time because the C++ RunReport writer opens the file without
  # creating parent dirs; the Python _SummaryCollector mkdirs defensively too.
  set(CONFORMANCE_OUT_DIR "${CMAKE_BINARY_DIR}/conformance_out")
  file(MAKE_DIRECTORY "${CONFORMANCE_OUT_DIR}")

  # ---- Conformance Python harness (Task 07.0; label "integration;conformance")
  # Out-of-process Python runners for the command conformance corpus. Target
  # name is conformance_<stem>; the second label lets `ctest -L conformance`
  # select the suite while the documented union -L "unit|contract|integration"
  # still includes it. SIMPLE_HTTP_BIN mirrors the CLI integration tests.
  us_scaled_timeout(_conformance_timeout 300)
  foreach(conformance_py_src IN LISTS CONFORMANCE_PY_SOURCES)
    get_filename_component(conformance_py_name ${conformance_py_src} NAME_WE)
    # -I runs Python in isolated mode: it ignores only PYTHON* environment
    # variables (not others) and does not add the script's own directory to
    # sys.path; 00_corpus_lint.py inserts the repo root onto sys.path explicitly
    # from __file__, so imports still resolve. The non-PYTHON*-prefixed
    # URLSHORTENER_TEST_TIMEOUT_SCALE is still visible to the harness.
    add_test(
      NAME conformance_${conformance_py_name}
      COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/${conformance_py_src}
    )
    set_tests_properties(conformance_${conformance_py_name} PROPERTIES
      ENVIRONMENT
        "SIMPLE_HTTP_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_CONFORMANCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance;URLSHORTENER_CONFORMANCE_OUT=${CONFORMANCE_OUT_DIR};URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
      TIMEOUT ${_conformance_timeout}
      LABELS "integration;conformance"
    )
  endforeach()

  # ---- Authorization-matrix drift guard (Task 07.0 subtask 15 carry-forward) --
  # tools/conformance_gen_authz.py regenerates 42_authorization_matrix.json from
  # the live registry; its --check mode fails if the committed file is stale (a
  # mutating command added without regenerating). Registered as its own test next
  # to conformance_00_corpus_lint so the committed matrix is drift-guarded on
  # every run, independent of the coverage gate that consumes it.
  add_test(
    NAME conformance_authz_matrix_check
    COMMAND ${Python3_EXECUTABLE} -I
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/conformance_gen_authz.py --check
  )
  us_scaled_timeout(_authz_timeout 120)
  set_tests_properties(conformance_authz_matrix_check PROPERTIES
    ENVIRONMENT "SIMPLE_HTTP_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
    TIMEOUT ${_authz_timeout}
    LABELS "integration;conformance"
  )

  # ---- Conformance C++ support library + runners (Task 07.0 subtask 03) ----
  # conformance_support is a test-only static library holding the mini JSON DOM,
  # corpus loader, matcher/normalizer and case runner. It links
  # url_shortener_common but is NEVER linked into any product target (decision
  # log D3; 07.0/21 enforces the include boundary). The support .cpp files live
  # in their own CONFORMANCE_SUPPORT_CPP list so the CLAUDE.md "list every .cpp"
  # rule holds without adding them to url_shortener_common.
  add_library(conformance_support STATIC ${CONFORMANCE_SUPPORT_CPP})
  target_compile_features(conformance_support PUBLIC cxx_std_17)
  target_include_directories(conformance_support PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/support
      ${CMAKE_CURRENT_SOURCE_DIR}/include
  )
  target_link_libraries(conformance_support PUBLIC url_shortener_common)

  # Each runner under tests/conformance/runners becomes conformance__<stem> (a
  # dedicated loop, not the generic <parent_dir>__<stem> macro) with the corpus
  # directory baked in via CONFORMANCE_CORPUS_DIR and the second label
  # "conformance" so `ctest -L conformance` selects it.
  foreach(conformance_cpp_src IN LISTS CONFORMANCE_CPP_SOURCES)
    get_filename_component(conformance_cpp_name ${conformance_cpp_src} NAME_WE)
    set(conformance_cpp_target "conformance__${conformance_cpp_name}")
    add_executable(${conformance_cpp_target}
        ${CMAKE_CURRENT_SOURCE_DIR}/${conformance_cpp_src}
    )
    target_compile_features(${conformance_cpp_target} PRIVATE cxx_std_17)
    target_include_directories(${conformance_cpp_target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/support
    )
    target_compile_definitions(${conformance_cpp_target} PRIVATE
        CONFORMANCE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance")
    target_link_libraries(${conformance_cpp_target}
      PRIVATE
        conformance_support
        Boost::unit_test_framework
    )
    add_test(NAME ${conformance_cpp_target} COMMAND ${conformance_cpp_target})
    set_tests_properties(${conformance_cpp_target} PROPERTIES
        ENVIRONMENT "URLSHORTENER_CONFORMANCE_OUT=${CONFORMANCE_OUT_DIR}"
        LABELS "integration;conformance")
  endforeach()

  # ---- Conformance TUI client-seam runner (Task 07.0 subtask 10) ----
  # Built only when URLSHORTENER_ENABLE_TUI is ON. The runner and its adapter
  # (CONFORMANCE_TUI_CPP_SOURCES) compile into one executable that links the
  # FTXUI-free TUI model library (for tui::InProcessClient) alongside
  # conformance_support; the adapter is NOT part of conformance_support, so that
  # library stays TUI-agnostic and still builds with TUI=OFF (decision log D3,
  # C8). With TUI=OFF the target does not exist and the test is not registered.
  if(URLSHORTENER_ENABLE_TUI)
    add_executable(conformance__02_tui_client_corpus
        ${CONFORMANCE_TUI_CPP_SOURCES}
    )
    target_compile_features(conformance__02_tui_client_corpus PRIVATE cxx_std_17)
    target_include_directories(conformance__02_tui_client_corpus PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/support
    )
    target_compile_definitions(conformance__02_tui_client_corpus PRIVATE
        CONFORMANCE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance")
    target_link_libraries(conformance__02_tui_client_corpus
      PRIVATE
        conformance_support
        url_shortener_tui_model
        Boost::unit_test_framework
    )
    add_test(NAME conformance__02_tui_client_corpus
        COMMAND conformance__02_tui_client_corpus)
    set_tests_properties(conformance__02_tui_client_corpus PROPERTIES
        ENVIRONMENT "URLSHORTENER_CONFORMANCE_OUT=${CONFORMANCE_OUT_DIR}"
        LABELS "integration;conformance")
  endif()

  # ---- Coverage-gate ordering (Task 07.0 subtask 15) ----
  # The coverage gate (conformance_20_coverage_gate, registered by the
  # CONFORMANCE_PY_SOURCES loop) reads the per-transport run summaries, so order
  # it after every corpus runner that writes one. This block is placed after all
  # runner tests are registered so each if(TEST ...) guard sees a real target;
  # DEPENDS only affects scheduling and never the gate's own verdict, and an
  # absent runner (e.g. the TUI runner with TUI=OFF) is simply skipped.
  if(TEST conformance_20_coverage_gate)
    foreach(runner_test
        conformance__01_direct_registry_corpus
        conformance__02_tui_client_corpus
        conformance_10_cli_cmd_corpus
        conformance_11_stdio_corpus
        conformance_13_rest_generic_corpus
        conformance_14_rest_resource_corpus)
      if(TEST ${runner_test})
        set_property(TEST conformance_20_coverage_gate APPEND PROPERTY
            DEPENDS ${runner_test})
      endif()
    endforeach()
  endif()

  # The shared-SQLite scenario (subtask 02.0/14) spawns a long-lived server
  # process and polls its redirect path; run it serially so parallel ctest load
  # cannot starve its readiness/convergence deadlines. It already uses a dynamic
  # ephemeral port, but RUN_SERIAL removes contention from the other heavy tests.
  if(TEST cli_18_server_and_cli_share_sqlite)
    set_tests_properties(cli_18_server_and_cli_share_sqlite PROPERTIES
      RUN_SERIAL TRUE
    )
  endif()

  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/http_client_test/http_client_test.py)
    add_test(
      NAME http_client_test
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/http_client_test/http_client_test.py
    )
    us_scaled_timeout(_http_client_timeout 180)
    set_tests_properties(http_client_test PROPERTIES
      ENVIRONMENT "SIMPLE_HTTP_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
      TIMEOUT ${_http_client_timeout}
      LABELS "integration"
    )
  endif()

  # ---- E2E shell scenario tests (label "e2e") ----
  # The section scripts under tests/e2e/scripts/ are POSIX-shell + live-service
  # scenarios (they read /proc and drive a background HTTP service), so they are
  # registered only on non-Windows hosts where a bash interpreter is available.
  # Each section binds the same fixed port and shares tests/e2e/tmp, so they are
  # marked RUN_SERIAL to prevent parallel interference. Registering them here lets
  # a single ctest invocation cover every category, e.g.:
  #   ctest -L "unit|contract|integration|e2e"
  option(URLSHORTENER_ENABLE_E2E_TESTS
      "Register shell-based e2e scenario tests with CTest" ON)
  if(URLSHORTENER_ENABLE_E2E_TESTS AND NOT CMAKE_HOST_WIN32)
    find_program(BASH_EXECUTABLE bash)
    if(BASH_EXECUTABLE)
      foreach(e2e_section IN LISTS E2E_SECTIONS)
        add_test(
          NAME e2e_${e2e_section}
          COMMAND ${BASH_EXECUTABLE}
                  ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/scripts/run_section.sh
                  ${e2e_section}
          WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        us_scaled_timeout(_e2e_timeout 120)
        set_tests_properties(e2e_${e2e_section} PROPERTIES
          LABELS "e2e"
          RUN_SERIAL TRUE
          TIMEOUT ${_e2e_timeout}
        )
      endforeach()

      # ---- CLI e2e sections (standalone; no mock service; real binary) ----
      # These sections run the actual url_shortener binary in one-shot CLI mode
      # and assert stdout JSON and exit behaviour.  They are independent of the
      # mock HTTP service sections above.
      foreach(cli_section IN LISTS E2E_CLI_SECTIONS)
        add_test(
          NAME e2e_${cli_section}
          COMMAND ${BASH_EXECUTABLE}
                  ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/scripts/sections/${cli_section}.sh
          WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        us_scaled_timeout(_e2e_cli_timeout 30)
        set_tests_properties(e2e_${cli_section} PROPERTIES
          ENVIRONMENT "URLSHORTENER_BIN=$<TARGET_FILE:url_shortener>;URLSHORTENER_TEST_TIMEOUT_SCALE=${URLSHORTENER_TEST_TIMEOUT_SCALE}"
          LABELS "e2e"
          RUN_SERIAL TRUE
          TIMEOUT ${_e2e_cli_timeout}
        )
      endforeach()
    else()
      message(STATUS
          "URLSHORTENER_ENABLE_E2E_TESTS is ON but no bash interpreter was found; "
          "skipping e2e CTest registration.")
    endif()
  endif()
endif()

# ---- Install rules ----
if(NOT CMAKE_SKIP_INSTALL_RULES)
  include(cmake/install-rules.cmake)
endif()

# ---- Developer mode ----
if(NOT url_shortener_DEVELOPER_MODE)
  return()
elseif(NOT PROJECT_IS_TOP_LEVEL)
  message(
      AUTHOR_WARNING
      "Developer mode is intended for developers of url_shortener"
  )
endif()

include(cmake/dev-mode.cmake)
