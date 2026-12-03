cmake_minimum_required(VERSION 3.22)

project(AI_CoordinatorApp
    VERSION 0.1.0
    DESCRIPTION "Distributed Generative AI Model Coordinator in C++20"
    LANGUAGES CXX
)

# Standard C++20 global
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Găsire Threads (pthread pe Linux)
find_package(Threads REQUIRED)

# Target comun pentru flag-uri de compilare și warning-uri stricte
add_library(project_options INTERFACE)
target_compile_features(project_options INTERFACE cxx_std_20)
target_compile_options(project_options INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wsign-conversion
)

# ------------------------------------------------------------------------------
# Dependențe externe (FetchContent)
# ------------------------------------------------------------------------------
include(FetchContent)

# 1. Standalone Asio (header-only, fără Boost)
FetchContent_Declare(
    asio
    GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
    GIT_TAG        asio-1-30-2
    GIT_SHALLOW    TRUE
)

# 2. nlohmann/json (header-only)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

# 3. GoogleTest
set(INSTALL_GTEST OFF CACHE INTERNAL "")
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.14.0
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(asio nlohmann_json googletest)

# Asio nu oferă un CMakeLists.txt nativ; definim target-ul INTERFACE manual
add_library(asio_standalone INTERFACE)
target_include_directories(asio_standalone SYSTEM INTERFACE "${asio_SOURCE_DIR}/asio/include")
target_compile_definitions(asio_standalone INTERFACE
    ASIO_STANDALONE
    ASIO_NO_DEPRECATED
)
target_link_libraries(asio_standalone INTERFACE Threads::Threads)

# ------------------------------------------------------------------------------
# Modulele proiectului (vor fi populate în Fazele 1–6)
# ------------------------------------------------------------------------------
# Directorul comun de headere pentru target-urile interne
add_library(project_headers INTERFACE)
target_include_directories(project_headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")

# ------------------------------------------------------------------------------
# Testare (CTest + GoogleTest)
# ------------------------------------------------------------------------------
enable_testing()
include(GoogleTest)

add_executable(test_sanity tests/test_sanity.cpp)
target_link_libraries(test_sanity PRIVATE
    project_options
    project_headers
    asio_standalone
    nlohmann_json::nlohmann_json
    GTest::gtest_main
)
gtest_discover_tests(test_sanity)