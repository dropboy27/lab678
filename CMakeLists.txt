cmake_minimum_required(VERSION 3.16)
project(lab678 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_definitions(_POSIX_C_SOURCE=200809L)

find_package(Threads REQUIRED)

include_directories(include)

add_executable(controller src/controller.c src/protocol.c)
target_link_libraries(controller PRIVATE zmq)

add_executable(worker src/worker.c src/protocol.c)
target_link_libraries(worker PRIVATE zmq Threads::Threads)