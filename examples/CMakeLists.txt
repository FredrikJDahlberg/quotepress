# The examples as a project of their own, which uses an installed quotepress. The tests build them as well.
cmake_minimum_required(VERSION 3.22)
project(quotepress_examples LANGUAGES CXX)

find_package(quotepress 0.2 REQUIRED)

foreach(example IN ITEMS prices classes)
    add_executable(${example} ${example}.cpp)
    target_link_libraries(${example} PRIVATE quotepress::quotepress)
endforeach()
