cmake_minimum_required(VERSION 4.0)
project(LuaCppConsumer CXX)

add_library(lua_static INTERFACE)
add_subdirectory(../.. LuaCpp)

add_executable(luacpp_consumer main.cpp)
target_link_libraries(luacpp_consumer PRIVATE LuaCpp::LuaCpp)

enable_testing()
add_test(NAME luacpp_consumer_runs COMMAND luacpp_consumer)
