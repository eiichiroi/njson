# Builds the example against an installed njson, as another project would.
cmake_minimum_required(VERSION 3.25)
project(njson_find_package_test LANGUAGES CXX)

find_package(njson 0.1 REQUIRED)
add_executable(consumer ../../examples/chat_completion.cpp)
target_link_libraries(consumer PRIVATE njson::njson)
