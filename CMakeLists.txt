cmake_minimum_required(VERSION 4.3)

project(niches
        VERSION 0.1.0
        DESCRIPTION "A C++26 reflection-based niche-value library"
        HOMEPAGE_URL "https://github.com/goncalompontes/niches"
        LANGUAGES CXX
)

# ---------------------------------------------------------------------------
# Compiler requirements
# ---------------------------------------------------------------------------

if (NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR
            "niches requires GCC because it uses C++ reflection."
    )
endif()

# ---------------------------------------------------------------------------
# Project options
# ---------------------------------------------------------------------------
# Building as a top-level project (cloned and built directly) defaults to
# building tests/examples; consumed as a dependency (add_subdirectory,
# FetchContent, find_package) defaults to header-only, matching how
# well-behaved CMake libraries avoid dragging their own test suite - and
# doctest as its transitive dependency - into a consumer's build.

include(GNUInstallDirs)

# PROJECT_IS_TOP_LEVEL is set automatically by project() as of CMake 3.21,
# well below this file's own minimum of 4.3.
option(NICHES_BUILD_TESTS "Build the niches test suite" ${PROJECT_IS_TOP_LEVEL})
option(NICHES_BUILD_EXAMPLES "Build the niches example programs" ${PROJECT_IS_TOP_LEVEL})
option(NICHES_INSTALL "Generate install rules for niches" ${PROJECT_IS_TOP_LEVEL})

# ---------------------------------------------------------------------------
# Library (header-only)
# ---------------------------------------------------------------------------
# INTERFACE, not STATIC-with-an-empty-.cpp: niches has no translation unit
# of its own - every alternative type it derives a niche for is compiled
# into the *consumer's* own translation units. compile_features/
# compile_options are INTERFACE for the same reason: -freflection and
# C++26 aren't this target's own build settings (there's nothing here to
# build), they're requirements niches::niches propagates to whatever
# consumes it.

add_library(niches INTERFACE)
add_library(niches::niches ALIAS niches)

target_include_directories(niches INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(niches INTERFACE cxx_std_26)
target_compile_options(niches INTERFACE -freflection)

# ---------------------------------------------------------------------------
# Install / package config
# ---------------------------------------------------------------------------
# Lets a consumer do find_package(niches) and link niches::niches, the
# same way they'd consume any other installed CMake package.

if (NICHES_INSTALL)
    include(CMakePackageConfigHelpers)

    install(TARGETS niches
            EXPORT nichesTargets
    )

    install(DIRECTORY include/niches
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )

    install(EXPORT nichesTargets
            FILE nichesTargets.cmake
            NAMESPACE niches::
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/niches
    )

    configure_package_config_file(
            ${CMAKE_CURRENT_SOURCE_DIR}/cmake/nichesConfig.cmake.in
            ${CMAKE_CURRENT_BINARY_DIR}/nichesConfig.cmake
            INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/niches
    )

    write_basic_package_version_file(
            ${CMAKE_CURRENT_BINARY_DIR}/nichesConfigVersion.cmake
            VERSION ${PROJECT_VERSION}
            COMPATIBILITY SameMajorVersion
    )

    install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/nichesConfig.cmake
            ${CMAKE_CURRENT_BINARY_DIR}/nichesConfigVersion.cmake
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/niches
    )
endif ()

# ---------------------------------------------------------------------------
# Examples
# ---------------------------------------------------------------------------

if (NICHES_BUILD_EXAMPLES)
    foreach (example_name niche_basics variant_demo option_demo)
        add_executable(niches_example_${example_name}
                examples/${example_name}.cpp
        )

        target_link_libraries(niches_example_${example_name}
                PRIVATE
                niches::niches
        )
    endforeach ()
endif ()

# ---------------------------------------------------------------------------
# Testing
# ---------------------------------------------------------------------------

if (NICHES_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
            doctest
            GIT_REPOSITORY https://github.com/doctest/doctest.git
            GIT_TAG v2.4.11
    )
    # doctest v2.4.11's own CMakeLists.txt predates CMake's removal of
    # compatibility with cmake_minimum_required versions below 3.5.
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    FetchContent_MakeAvailable(doctest)
    unset(CMAKE_POLICY_VERSION_MINIMUM)

    add_executable(niches_test
            tests/main.cpp
            tests/niches_test.cpp
            tests/option_test.cpp
    )

    target_link_libraries(niches_test
            PRIVATE
            niches::niches
            doctest::doctest
    )

    enable_testing()

    add_test(
            NAME niches_test
            COMMAND niches_test
    )
endif ()
