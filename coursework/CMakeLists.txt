cmake_minimum_required(VERSION 3.16)
project(coursework LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_definitions(_POSIX_C_SOURCE=200809L)
add_compile_options(-Wall -Wextra -Wpedantic)

add_executable(server src/server.c src/process.c src/scheduler.c src/exchange.c)
add_executable(client src/client.c src/exchange.c)
