include(FetchContent)

function(fetch_soci_sqlite_and_postgres)
  set(SOCI_TESTS OFF CACHE BOOL "" FORCE)
  set(SOCI_STATIC ON CACHE BOOL "" FORCE)
  set(SOCI_SHARED OFF CACHE BOOL "" FORCE)
  set(SOCI_DB2 OFF CACHE BOOL "" FORCE)
  set(SOCI_FIREBIRD OFF CACHE BOOL "" FORCE)
  set(SOCI_MYSQL OFF CACHE BOOL "" FORCE)
  set(SOCI_ODBC OFF CACHE BOOL "" FORCE)
  set(SOCI_ORACLE OFF CACHE BOOL "" FORCE)
  set(SOCI_POSTGRESQL ON CACHE BOOL "" FORCE)
  set(SOCI_SQLITE3 ON CACHE BOOL "" FORCE)
  # SOCI >= 4.1 replaced the WITH_<BACKEND> options with SOCI_<BACKEND> and
  # emits a deprecation warning whenever WITH_<BACKEND> is defined at all.
  # Drop any stale copies left in existing build caches by older revisions.
  foreach(_legacy DB2 FIREBIRD MYSQL ODBC ORACLE POSTGRESQL SQLITE3)
    unset(WITH_${_legacy} CACHE)
  endforeach()

  # SOCI warns when embedded without output directories set. Set them in this
  # function scope only, so SOCI's subdirectory sees them but the parent
  # project's targets (url_shortener, tests) keep their current locations.
  # The values match what SOCI would pick by itself.
  if(NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
  endif()

  FetchContent_Declare(
    soci
    GIT_REPOSITORY https://github.com/SOCI/soci.git
    GIT_TAG v4.1.4
    GIT_SHALLOW TRUE
    GIT_SUBMODULES 3rdparty/fmt
  )

  FetchContent_MakeAvailable(soci)

  find_package(PostgreSQL REQUIRED)

  if(TARGET soci_core_static)
    target_include_directories(soci_core_static PUBLIC
        $<BUILD_INTERFACE:${soci_BINARY_DIR}/include>)
    add_library(SOCI::soci_core ALIAS soci_core_static)
  elseif(TARGET soci_core)
    add_library(SOCI::soci_core ALIAS soci_core)
  endif()

  if(TARGET soci_sqlite3_static)
    target_include_directories(soci_sqlite3_static PUBLIC
        $<BUILD_INTERFACE:${soci_BINARY_DIR}/include>)
    if(TARGET soci_core_static)
      target_link_libraries(soci_sqlite3_static soci_core_static)
    endif()
    add_library(SOCI::soci_sqlite3 ALIAS soci_sqlite3_static)
  elseif(TARGET soci_sqlite3)
    add_library(SOCI::soci_sqlite3 ALIAS soci_sqlite3)
  endif()

  if(TARGET soci_postgresql_static)
    target_include_directories(soci_postgresql_static PUBLIC
        $<BUILD_INTERFACE:${soci_BINARY_DIR}/include>
        ${PostgreSQL_INCLUDE_DIRS})
    if(TARGET soci_core_static)
      target_link_libraries(soci_postgresql_static soci_core_static)
    endif()
    add_library(SOCI::soci_postgresql ALIAS soci_postgresql_static)
  elseif(TARGET soci_postgresql)
    add_library(SOCI::soci_postgresql ALIAS soci_postgresql)
  endif()

  if(NOT TARGET SOCI::soci_core)
    message(FATAL_ERROR "SOCI core target is missing. Ensure SOCI fetch/configure succeeded.")
  endif()
  if(NOT TARGET SOCI::soci_sqlite3)
    message(FATAL_ERROR "SOCI SQLite3 backend target is missing. Enable SQLite backend.")
  endif()
  if(NOT TARGET SOCI::soci_postgresql)
    message(FATAL_ERROR "SOCI PostgreSQL backend target is missing. Install PostgreSQL client dev packages and enable backend.")
  endif()
endfunction()
