cmake_minimum_required(VERSION 3.22.1)
project("hihu_engine")

add_library(
    hihu_engine
    SHARED
    hihu_engine.cpp
)

find_library(
    log-lib
    log
)

target_link_libraries(
    hihu_engine
    ${log-lib}
)