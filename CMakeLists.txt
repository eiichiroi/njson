cmake_minimum_required(VERSION 3.25)
project(njson LANGUAGES CXX)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
  message(FATAL_ERROR "njson needs GCC 16 or later for C++26 reflection, found ${CMAKE_CXX_COMPILER_VERSION}. "
                      "Select another compiler with -DCMAKE_CXX_COMPILER=g++-16")
endif()

# Header-only: linking to njson::njson sets the include path and the compiler flags.
add_library(njson INTERFACE)
add_library(njson::njson ALIAS njson)
target_include_directories(njson INTERFACE include)
# -std is passed directly because older CMake versions do not know cxx_std_26 for GCC.
target_compile_options(njson INTERFACE -std=c++26 -freflection)

option(NJSON_BUILD_TESTS "Build the njson tests and example" ${PROJECT_IS_TOP_LEVEL})
if(NJSON_BUILD_TESTS)
  enable_testing()
  add_executable(njson_test tests/njson_test.cpp)
  target_link_libraries(njson_test PRIVATE njson::njson)
  target_compile_options(njson_test PRIVATE -Wall -Wextra)
  add_test(NAME njson_test COMMAND njson_test)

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
