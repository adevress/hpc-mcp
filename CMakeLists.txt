cmake_minimum_required(VERSION 3.22)

# mhpc.pc.in is the single source of truth for the project version.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/mhpc.pc.in" MHPC_PC_VERSION_LINE
     REGEX "^Version:[ \t]*[0-9]+\\.[0-9]+\\.[0-9]+")
if(NOT MHPC_PC_VERSION_LINE)
  message(FATAL_ERROR "mhpc.pc.in must declare a x.y.z Version field")
endif()
string(REGEX REPLACE "^Version:[ \t]*" "" MHPC_VERSION "${MHPC_PC_VERSION_LINE}")

project(mhpc VERSION ${MHPC_VERSION} LANGUAGES C CXX)

string(REPLACE "." ";" MHPC_VERSION_COMPONENTS "${MHPC_VERSION}")
list(GET MHPC_VERSION_COMPONENTS 0 MHPC_VERSION_MAJOR)
list(GET MHPC_VERSION_COMPONENTS 1 MHPC_VERSION_MINOR)
list(GET MHPC_VERSION_COMPONENTS 2 MHPC_VERSION_PATCH)

include(CTest)
include(GNUInstallDirs)

option(MHPC_COVERAGE "Enable coverage instrumentation" OFF)
option(MHPC_SANITIZER_ADDRESS "Enable AddressSanitizer" OFF)
option(MHPC_SANITIZER_UNDEFINED "Enable UndefinedBehaviorSanitizer" OFF)
option(MHPC_LTO "Enable link-time optimization" ON)
option(MHPC_BUILD_TESTS "Build mhpc tests" ON)
option(MHPC_BUILD_BENCHES "Build mhpc benchmarks" ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# -Wconversion is reported (the code must stay conversion clean) but not turned
# into an error so third-party headers pulled transitively never break the build.
set(MHPC_COMMON_FLAGS
    "-Wall"
    "-Wextra"
    "-Wpedantic"
    "-Wshadow"
    "-Wformat-security"
    "-fno-omit-frame-pointer"
    "-fwrapv")

if(MHPC_SANITIZER_ADDRESS)
  list(APPEND MHPC_COMMON_FLAGS "-fsanitize=address,undefined" "-fno-sanitize-recover=all")
  list(APPEND MHPC_COMMON_LINK_FLAGS "-fsanitize=address,undefined")
endif()
if(MHPC_SANITIZER_UNDEFINED)
  list(APPEND MHPC_COMMON_FLAGS "-fsanitize=undefined" "-fno-sanitize-recover=all")
  list(APPEND MHPC_COMMON_LINK_FLAGS "-fsanitize=undefined")
endif()

if(MHPC_LTO AND NOT MHPC_SANITIZER_ADDRESS AND NOT MHPC_SANITIZER_UNDEFINED)
  list(APPEND MHPC_COMMON_FLAGS "-flto")
  list(APPEND MHPC_COMMON_LINK_FLAGS "-flto")
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    find_program(MHPC_GCC_AR NAMES gcc-ar)
    find_program(MHPC_GCC_RANLIB NAMES gcc-ranlib)
    if(MHPC_GCC_AR AND MHPC_GCC_RANLIB)
      set(CMAKE_AR "${MHPC_GCC_AR}" CACHE FILEPATH "" FORCE)
      set(CMAKE_RANLIB "${MHPC_GCC_RANLIB}" CACHE FILEPATH "" FORCE)
      set(CMAKE_AR "${MHPC_GCC_AR}")
      set(CMAKE_RANLIB "${MHPC_GCC_RANLIB}")
    endif()
  endif()
endif()

if(MHPC_COVERAGE)
  list(APPEND MHPC_COMMON_FLAGS "--coverage")
  list(APPEND MHPC_COMMON_LINK_FLAGS "--coverage")
endif()

set(MHPC_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${MHPC_GENERATED_DIR}/mhpc")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/mhpc/version_config.hpp.in"
               "${MHPC_GENERATED_DIR}/mhpc/version_config.hpp" @ONLY)

add_subdirectory(external)
add_subdirectory(src)

configure_file(mhpc.pc.in "${CMAKE_CURRENT_BINARY_DIR}/mhpc.pc" @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/mhpc.pc" DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
install(TARGETS mhpc_lib ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(TARGETS mhpc RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES "${MHPC_GENERATED_DIR}/mhpc/version_config.hpp"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/mhpc")
