# The example as a project of its own, which uses an installed quotepress. The tests build the example as well.
cmake_minimum_required(VERSION 3.22)
project(quotepress_examples LANGUAGES CXX)

find_package(quotepress 0.1 REQUIRED)

add_executable(prices prices.cpp)
target_link_libraries(prices PRIVATE quotepress::quotepress)
