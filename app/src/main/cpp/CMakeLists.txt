cmake_minimum_required(VERSION 3.22.1)
project("hihu_engine")

add_executable(
    hihu_engine
    hihu_engine.cpp
)

set_target_properties(
    hihu_engine
    PROPERTIES
    PREFIX "lib"
    SUFFIX ".so"
)

find_library(
    log-lib
    log
)

target_link_libraries(
    hihu_engine
    ${log-lib}
)