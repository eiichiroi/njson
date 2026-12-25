cmake_minimum_required(VERSION 3.25)
project(njson VERSION 0.1.0 LANGUAGES CXX)
include(GNUInstallDirs)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
  message(FATAL_ERROR "njson needs GCC 16 or later for C++26 reflection, found ${CMAKE_CXX_COMPILER_VERSION}. "
                      "Select another compiler with -DCMAKE_CXX_COMPILER=g++-16")
endif()

# Header-only: linking to njson::njson sets the include path and the compiler flags.
add_library(njson INTERFACE)
add_library(njson::njson ALIAS njson)
target_include_directories(njson INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                                           $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
# -std is passed directly because older CMake versions do not know cxx_std_26 for GCC.
target_compile_options(njson INTERFACE -std=c++26 -freflection)

# "cmake --install" puts the header and the files for find_package(njson) in place.
option(NJSON_INSTALL "Install njson" ${PROJECT_IS_TOP_LEVEL})
if(NJSON_INSTALL)
  include(CMakePackageConfigHelpers)
  set(NJSON_CMAKE_DIR ${CMAKE_INSTALL_DATADIR}/cmake/njson)
  write_basic_package_version_file(njsonConfigVersion.cmake COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
  install(TARGETS njson EXPORT njson)
  install(EXPORT njson NAMESPACE njson:: FILE njsonConfig.cmake DESTINATION ${NJSON_CMAKE_DIR})
  install(FILES include/njson.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/njsonConfigVersion.cmake DESTINATION ${NJSON_CMAKE_DIR})
endif()

option(NJSON_BUILD_TESTS "Build the njson tests and example" ${PROJECT_IS_TOP_LEVEL})
if(NJSON_BUILD_TESTS)
  enable_testing()

  # Uses an installed GoogleTest if there is one, and downloads it otherwise.
  include(FetchContent)
  FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.tar.gz
    URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
    FIND_PACKAGE_ARGS NAMES GTest)
  set(INSTALL_GTEST OFF)
  set(BUILD_GMOCK OFF)
  FetchContent_MakeAvailable(googletest)
  include(GoogleTest)

  add_executable(njson_test tests/njson_test.cpp)
  target_link_libraries(njson_test PRIVATE njson::njson GTest::gtest_main)
  target_compile_options(njson_test PRIVATE -Wall -Wextra)
  gtest_discover_tests(njson_test)

  # The example runs without a network, so it is built and run as a test to keep it working.
  add_executable(chat_completion examples/chat_completion.cpp)
  target_link_libraries(chat_completion PRIVATE njson::njson)
  target_compile_options(chat_completion PRIVATE -Wall -Wextra)
  add_test(NAME chat_completion COMMAND chat_completion)
endif()

# Developer targets: "format" rewrites the sources, "format-check" only fails if they need formatting.
if(PROJECT_IS_TOP_LEVEL)
  find_program(CLANG_FORMAT clang-format)
  if(CLANG_FORMAT)
    file(GLOB NJSON_SOURCES CONFIGURE_DEPENDS include/*.hpp tests/*.cpp examples/*.cpp)
    add_custom_target(format COMMAND ${CLANG_FORMAT} -i ${NJSON_SOURCES})
    add_custom_target(format-check COMMAND ${CLANG_FORMAT} --dry-run -Werror ${NJSON_SOURCES})
  endif()
endif()
