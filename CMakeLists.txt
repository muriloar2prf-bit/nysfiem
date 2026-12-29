cmake_minimum_required(VERSION 3.20)
project(NyxFiveM CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(NyxFiveM WIN32 main.cpp)
target_link_libraries(NyxFiveM PRIVATE user32 gdi32 advapi32 shell32)
target_compile_options(NyxFiveM PRIVATE $<$<CONFIG:Release>:/O2 /MT>)
