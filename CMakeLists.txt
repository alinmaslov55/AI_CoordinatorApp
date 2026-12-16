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
# Modulele proiectului
# ------------------------------------------------------------------------------
add_library(project_headers INTERFACE)
target_include_directories(project_headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")

# Modul Faza 1: Core
file(GLOB_RECURSE AI_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp"
)
add_library(ai_core STATIC ${AI_CORE_SOURCES})
target_link_libraries(ai_core
    PUBLIC
        project_headers
        nlohmann_json::nlohmann_json
    PRIVATE
        project_options
)

# Modul Faza 1: Network (TCP framing & client)
file(GLOB_RECURSE AI_NETWORK_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/network/*.cpp"
)
add_library(ai_network STATIC ${AI_NETWORK_SOURCES})
target_link_libraries(ai_network
    PUBLIC
        project_headers
        asio_standalone
    PRIVATE
        project_options
)

# Modul Faza 2: Adaptoare modele AI (Adapter pattern)
file(GLOB_RECURSE AI_ADAPTERS_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/adapters/*.cpp"
)
list(REMOVE_ITEM AI_ADAPTERS_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/adapters/register_builtin_adapters.cpp"
)
add_library(ai_adapters STATIC ${AI_ADAPTERS_SOURCES})
target_link_libraries(ai_adapters
    PUBLIC
        ai_core
        ai_network
    PRIVATE
        project_options
)

# Modul Faza 2: Bibliotecă și executabil pentru nodurile de procesare AI
add_library(worker_node_lib STATIC
    src/worker_node/worker_server.cpp
)
target_include_directories(worker_node_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/worker_node")
target_link_libraries(worker_node_lib
    PUBLIC
        project_headers
        ai_network
        nlohmann_json::nlohmann_json
    PRIVATE
        project_options
)

add_executable(worker_node src/worker_node/main.cpp)
target_link_libraries(worker_node PRIVATE
    project_options
    worker_node_lib
)

# Modul Faza 3: Patterns (Observer / MetricsCollector; în Faza 5 adăugăm Strategy & Facade)
file(GLOB_RECURSE AI_PATTERNS_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/patterns/*.cpp"
)
add_library(ai_patterns STATIC ${AI_PATTERNS_SOURCES})
target_link_libraries(ai_patterns
    PUBLIC
        ai_core
    PRIVATE
        project_options
)

# Modul Faza 3: Metaprogramare (AdapterRegistry + MonitoringProxy)
file(GLOB_RECURSE AI_METAPROGRAMMING_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/metaprogramming/*.cpp"
)
add_library(ai_metaprogramming STATIC ${AI_METAPROGRAMMING_SOURCES})
target_link_libraries(ai_metaprogramming
    PUBLIC
        ai_core
        ai_patterns
    PRIVATE
        project_options
)

# Modul Faza 4: Concurrency (ThreadSafeQueue, ThreadPool, AsyncFanOut)
add_library(ai_concurrency STATIC
    src/concurrency/thread_pool.cpp
)
target_link_libraries(ai_concurrency
    PUBLIC
        project_headers
        Threads::Threads
    PRIVATE
        project_options
)

# Modul Faza 5: Orchestrare (Strategy + Facade)
add_library(ai_orchestration STATIC
    src/patterns/routing_strategy.cpp
    src/patterns/coordinator_facade.cpp
)
target_link_libraries(ai_orchestration
    PUBLIC
        ai_core
        ai_concurrency
        ai_patterns
        ai_metaprogramming
    PRIVATE
        project_options
)

# Auto-înregistrare built-in adapters ca OBJECT library (evită static archive stripping)
add_library(ai_builtin_adapters_obj OBJECT
    src/adapters/register_builtin_adapters.cpp
)
target_link_libraries(ai_builtin_adapters_obj PRIVATE
    project_options
    ai_adapters
    ai_metaprogramming
)

add_library(ai_builtin_adapters INTERFACE)
target_sources(ai_builtin_adapters INTERFACE $<TARGET_OBJECTS:ai_builtin_adapters_obj>)
target_link_libraries(ai_builtin_adapters INTERFACE
    ai_adapters
    ai_metaprogramming
)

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

add_executable(test_framing tests/test_framing.cpp)
target_link_libraries(test_framing PRIVATE
    project_options
    ai_core
    ai_network
    GTest::gtest_main
)
gtest_discover_tests(test_framing)

add_executable(test_adapters tests/test_adapters.cpp)
target_link_libraries(test_adapters PRIVATE
    project_options
    ai_adapters
    worker_node_lib
    GTest::gtest_main
)
gtest_discover_tests(test_adapters)

add_executable(test_metaprogramming tests/test_metaprogramming.cpp)
target_link_libraries(test_metaprogramming PRIVATE
    project_options
    ai_builtin_adapters
    worker_node_lib
    GTest::gtest_main
)
gtest_discover_tests(test_metaprogramming)

add_executable(test_concurrency tests/test_concurrency.cpp)
target_link_libraries(test_concurrency PRIVATE
    project_options
    ai_concurrency
    GTest::gtest_main
)
gtest_discover_tests(test_concurrency)

add_executable(test_patterns tests/test_patterns.cpp)
target_link_libraries(test_patterns PRIVATE
    project_options
    ai_orchestration
    GTest::gtest_main
)
gtest_discover_tests(test_patterns)