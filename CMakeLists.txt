cmake_minimum_required(VERSION 4.3)

project(niches LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Compiler requirements
# ---------------------------------------------------------------------------

if (NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR
            "niches requires GCC because it uses C++ reflection."
    )
endif()

# ---------------------------------------------------------------------------
# Language configuration
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Library
# ---------------------------------------------------------------------------

add_library(niches STATIC
        src/library.cpp
)

target_compile_options(niches
        PRIVATE
        -freflection
)

target_include_directories(niches
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# ---------------------------------------------------------------------------
# Examples
# ---------------------------------------------------------------------------

foreach (example_name niche_basics variant_demo option_demo)
    add_executable(niches_example_${example_name}
            examples/${example_name}.cpp
    )

    target_compile_options(niches_example_${example_name}
            PRIVATE
            -freflection
    )

    target_link_libraries(niches_example_${example_name}
            PRIVATE
            niches
    )
endforeach ()

# ---------------------------------------------------------------------------
# Testing
# ---------------------------------------------------------------------------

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

target_compile_options(niches_test
        PRIVATE
        -freflection
)

target_link_libraries(niches_test
        PRIVATE
        niches
        doctest::doctest
)

enable_testing()

add_test(
        NAME niches_test
        COMMAND niches_test
)