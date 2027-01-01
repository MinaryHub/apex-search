cmake_minimum_required(VERSION 3.16)

project(apex_search
    VERSION 1.1.0
    DESCRIPTION "APEX-Search: Adaptive Piecewise Entropy-Routed Vector Search & 3-Tier Dynamic LSM Engine"
    HOMEPAGE_URL "https://github.com/MinaryHub/apex-search"
    LANGUAGES C CXX
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(APEX_IS_TOP_LEVEL OFF)
if(CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
    set(APEX_IS_TOP_LEVEL ON)
endif()

option(APEX_BUILD_C_LIBRARY   "Build C99 shared (.so) and static (.a) FFI libraries" ON)
option(APEX_BUILD_EXAMPLES    "Build APEX-Search C++20 and C99 example programs" ${APEX_IS_TOP_LEVEL})
option(APEX_BUILD_DEMO        "Build APEX-Search interactive CLI demo and Xeon probe" ${APEX_IS_TOP_LEVEL})
option(APEX_BUILD_TESTS       "Build APEX-Search correctness and fuzz test suite" ${APEX_IS_TOP_LEVEL})
option(APEX_BUILD_BENCHMARKS  "Build full SOTA benchmark executables" OFF)
option(APEX_ENABLE_NATIVE_ARCH "Enable -march=native on GCC/Clang x86_64 builds" ON)

find_package(Threads REQUIRED)

# ============================================================================
# Header-Only Interface Library Target: apex_search::apex_search
# ============================================================================
add_library(apex_search INTERFACE)
add_library(apex_search::apex_search ALIAS apex_search)

target_compile_features(apex_search INTERFACE cxx_std_20)
target_include_directories(apex_search INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(apex_search INTERFACE Threads::Threads)

function(apex_configure_target tgt)
    target_link_libraries(${tgt} PRIVATE apex_search::apex_search)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${tgt} PRIVATE
            -Wall -Wextra
            $<$<CONFIG:Release>:-O3>
            $<$<CONFIG:RelWithDebInfo>:-O3>
        )
        if(APEX_ENABLE_NATIVE_ARCH AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
            target_compile_options(${tgt} PRIVATE -march=native)
        endif()
    elseif(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 $<$<CONFIG:Release>:/O2>)
    endif()
endfunction()

# ============================================================================
# C99 Shared (.so) & Static (.a) FFI Libraries
# ============================================================================
if(APEX_BUILD_C_LIBRARY)
    add_library(apex_search_shared SHARED src/apex_search_c.cpp)
    set_target_properties(apex_search_shared PROPERTIES
        OUTPUT_NAME apex_search
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
        CXX_VISIBILITY_PRESET hidden
    )
    apex_configure_target(apex_search_shared)

    add_library(apex_search_static STATIC src/apex_search_c.cpp)
    set_target_properties(apex_search_static PROPERTIES
        OUTPUT_NAME apex_search
        POSITION_INDEPENDENT_CODE ON
    )
    apex_configure_target(apex_search_static)
endif()

# ============================================================================
# Developer Examples
# ============================================================================
if(APEX_BUILD_EXAMPLES)
    add_executable(01_quickstart_static examples/01_quickstart_static.cpp)
    apex_configure_target(01_quickstart_static)

    add_executable(02_hugepage_multithread examples/02_hugepage_multithread.cpp)
    apex_configure_target(02_hugepage_multithread)

    add_executable(03_dynamic_lsm_htap examples/03_dynamic_lsm_htap.cpp)
    apex_configure_target(03_dynamic_lsm_htap)

    add_executable(04_single_header_minimal examples/04_single_header_minimal.cpp)
    target_include_directories(04_single_header_minimal PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/single_include")
    target_compile_features(04_single_header_minimal PRIVATE cxx_std_20)
    target_link_libraries(04_single_header_minimal PRIVATE Threads::Threads)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(04_single_header_minimal PRIVATE -Wall -Wextra $<$<CONFIG:Release>:-O3>)
        if(APEX_ENABLE_NATIVE_ARCH AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
            target_compile_options(04_single_header_minimal PRIVATE -march=native)
        endif()
    endif()

    if(APEX_BUILD_C_LIBRARY)
        add_executable(05_c_abi_example examples/05_c_abi_example.c)
        target_include_directories(05_c_abi_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(05_c_abi_example PRIVATE apex_search_shared)
    endif()
endif()

# ============================================================================
# Interactive CLI Demo & Hardware Probe
# ============================================================================
if(APEX_BUILD_DEMO)
    add_executable(apex_cli_demo demo/apex_cli_demo.cpp)
    target_include_directories(apex_cli_demo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
    apex_configure_target(apex_cli_demo)

    add_executable(apex_probe benchmarks/apex_probe.cpp)
    target_include_directories(apex_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
    apex_configure_target(apex_probe)
endif()

# ============================================================================
# Tests (CTest)
# ============================================================================
if(APEX_BUILD_TESTS)
    enable_testing()
    add_executable(apex_test_correctness tests/test_correctness.cpp)
    target_include_directories(apex_test_correctness PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
    apex_configure_target(apex_test_correctness)
    add_test(NAME apex_correctness_and_fuzz COMMAND apex_test_correctness)
endif()

# ============================================================================
# Full SOTA Benchmark Suite (Optional)
# ============================================================================
if(APEX_BUILD_BENCHMARKS)
    add_executable(bench_apex benchmarks/bench_main.cpp)
    target_include_directories(bench_apex PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
    apex_configure_target(bench_apex)

    add_executable(bench_extensions benchmarks/bench_extensions.cpp)
    target_include_directories(bench_extensions PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
    apex_configure_target(bench_extensions)
endif()

# ============================================================================
# Installation & Package Export (find_package(apex_search))
# ============================================================================
install(TARGETS apex_search
    EXPORT apex_searchTargets
)

if(APEX_BUILD_C_LIBRARY)
    install(TARGETS apex_search_shared apex_search_static
        EXPORT apex_searchTargets
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/apex"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/single_include/apex_search_all.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/apex"
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apex_searchConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/apex_searchConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/apex_search"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/apex_searchConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(EXPORT apex_searchTargets
    FILE apex_searchTargets.cmake
    NAMESPACE apex_search::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/apex_search"
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/apex_searchConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/apex_searchConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/apex_search"
)
