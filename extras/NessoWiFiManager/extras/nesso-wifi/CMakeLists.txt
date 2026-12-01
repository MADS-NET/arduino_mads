cmake_minimum_required(VERSION 3.24)
project(nesso-wifi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
# rang declares cmake_minimum_required < 3.5, which CMake 4 rejects
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(SIMPLEBLE_INSTALL OFF CACHE BOOL "" FORCE)
set(CXXOPTS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CXXOPTS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CXXOPTS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)

FetchContent_Declare(simpleble
  GIT_REPOSITORY https://github.com/simpleble/simpleble.git
  GIT_TAG v1.4.0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR simpleble)
FetchContent_Declare(cxxopts
  GIT_REPOSITORY https://github.com/jarro2783/cxxopts.git
  GIT_TAG v3.2.0
  GIT_SHALLOW TRUE)
FetchContent_Declare(fmt
  GIT_REPOSITORY https://github.com/fmtlib/fmt.git
  GIT_TAG 11.2.0
  GIT_SHALLOW TRUE)
FetchContent_Declare(rang
  GIT_REPOSITORY https://github.com/agauniyal/rang.git
  GIT_TAG v3.2
  GIT_SHALLOW TRUE)
FetchContent_Declare(nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(simpleble cxxopts fmt rang nlohmann_json)

add_executable(nesso-wifi main.cpp)
target_link_libraries(nesso-wifi PRIVATE simpleble::simpleble cxxopts::cxxopts
                      fmt::fmt rang nlohmann_json::nlohmann_json)
if(MSVC)
  target_compile_options(nesso-wifi PRIVATE /W4 /utf-8)
else()
  target_compile_options(nesso-wifi PRIVATE -Wall -Wextra)
endif()
