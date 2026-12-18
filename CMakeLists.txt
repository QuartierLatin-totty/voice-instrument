cmake_minimum_required(VERSION 3.20)
project(voice_instrument_phase0 VERSION 0.1.0 LANGUAGES CXX)

add_library(voice_rt INTERFACE)
target_include_directories(voice_rt INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(voice_rt INTERFACE cxx_std_20)

find_package(Threads REQUIRED)
add_executable(voice_rt_tests tests/voice_rt_tests.cpp)
target_link_libraries(voice_rt_tests PRIVATE voice_rt Threads::Threads)
if(MSVC)
  target_compile_options(voice_rt_tests PRIVATE /W4 /permissive- /EHsc)
else()
  target_compile_options(voice_rt_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

enable_testing()
add_test(NAME voice_rt_tests COMMAND voice_rt_tests)
