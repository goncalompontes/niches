# niches

A header-only C++26 library that derives a type's **niche** — spare,
otherwise-unused bit patterns — at compile time, so a tagged union or
optional can recognize an absent/sentinel state without paying for a
separate discriminant. It mirrors how Rust lays out `Option<bool>`,
`Option<&T>`, and `Option<NonZero<T>>` at exactly the size of the payload
alone, and extends that automatically to arbitrary user-defined struct
types via C++26 reflection.

```cpp
struct Point { double x, y; bool valid; };

niches::Variant<Point, int> v = niches::Variant<Point, int>(std::in_place_type<Point>, 1.0, 2.0, true);

static_assert(sizeof(v) == sizeof(Point)); // no discriminant - Point's own
                                            // 'valid' bool donates a spare
                                            // pattern the Variant reuses as its tag
```

> **Status: experimental / research-grade.** This library depends on C++26
> reflection (`std::meta`, `template for`), which is not yet a ratified
> standard and is currently only implemented, experimentally, by GCC (behind
> `-freflection`). No other compiler implements it yet. Expect API and
> compiler-flag churn as the reflection proposal (P2996) itself evolves.

## What it ships

- **`niches::Range`** — the `{offset, width, valid_start, valid_end}` niche
  descriptor, encoded the same way `rustc_abi`'s `Niche`/`WrappingRange` are.
- **`niches::Niche<T>`** — `has_niche` / `range` for any type: hand-specialized
  for `bool`, pointers, references, and the `NonZero<T>`/`NonNull<T>` wrappers
  below, plus an automatic reflection-driven derivation path for arbitrary
  class/struct types (recursing through bases and members, including
  private/protected ones, and picking the first niche-bearing field found).
- **`niches::Variant<Ts...>`** — a tagged union, `std::variant`-inspired but
  with a type-based (not index-based) API: `create<T>`, `holds<T>`,
  `match(...)`, `if_let<T>(...)`, `emplace<T>(...)`. Drops its discriminant
  entirely whenever a niche is available among `Ts...`.
- **`niches::Option<T>`** — a niche-aware "maybe a `T`", built as
  `Variant<Some<T>, None>` rather than hand-rolled, so it inherits all of
  `Variant`'s niche-optimization and exception-safety machinery for free.
- **`NonZero<T>`, `NonNull<T>`** — minimal wrapper types demonstrating the
  manual-specialization path for `Niche<T>`.

See `examples/` for runnable tours of each (`niche_basics.cpp`,
`variant_demo.cpp`, `option_demo.cpp`).

## Quick examples

**A niche-optimized `Option`:**

```cpp
#include "niches/niches.hpp"

auto some = niches::Option<bool>(std::in_place, true);
auto none = niches::Option<bool>();

static_assert(sizeof(some) == sizeof(bool)); // no extra byte for "has a value"

some.if_some([](bool& b) { /* ... */ });
int x = none.if_some([](bool&) { return 1; }, /* else */ [] { return -1; });
```

**Automatic niche derivation for your own types** — no opt-in needed for a
trivially-copyable struct:

```cpp
struct Handle { void* ptr; }; // a null pointer is never a valid Handle

static_assert(niches::Niche<Handle>::has_niche); // derived automatically
static_assert(sizeof(niches::Option<Handle>) == sizeof(Handle));
```

**`Variant<Ts...>::match`** — exhaustive, overload-set dispatch:

```cpp
using V = niches::Variant<Point, int>;
auto v = V(std::in_place_type<Point>, 1.0, 2.0, true);

const char* description = v.match(
    [](Point& p) { return p.valid ? "a valid Point" : "an invalid Point"; },
    [](int&) { return "an int"; });
```

## Requirements

- **GCC 16 or newer**, built with (or otherwise providing) `-freflection`
  support. This is currently the *only* compiler implementing C++26
  reflection. `CMakeLists.txt` hard-errors on any other compiler ID.
- **CMake 4.3+**.
- A C++26-capable standard library (`<meta>`, `<compare>`, deducing-this,
  etc. — ships with a matching GCC/libstdc++ install).

The library itself is header-only, allocation-free, and does not throw. The
code comments in `include/niches/*.hpp` are currently the primary design
documentation — each type's rationale (why a decision was made, not just
what it does) is written inline next to it.

## Using it

### As a subdirectory / `FetchContent`

```cmake
include(FetchContent)
FetchContent_Declare(
        niches
        GIT_REPOSITORY https://github.com/goncalompontes/niches.git
        GIT_TAG main # pin to a commit/tag in real use
)
FetchContent_MakeAvailable(niches)

target_link_libraries(your_target PRIVATE niches::niches)
```

Because `niches` is header-only, this adds no compiled artifact of its own —
linking `niches::niches` just propagates the include path and the required
`-freflection`/C++26 compile settings to `your_target`.

### As an installed package

```sh
cmake -S . -B build -DNICHES_BUILD_TESTS=OFF -DNICHES_BUILD_EXAMPLES=OFF
cmake --build build
cmake --install build --prefix /your/prefix
```

```cmake
find_package(niches REQUIRED)
target_link_libraries(your_target PRIVATE niches::niches)
```

## Building this repo

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

Building at the top level (as opposed to being consumed via
`add_subdirectory`/`FetchContent`) defaults `NICHES_BUILD_TESTS` and
`NICHES_BUILD_EXAMPLES` to `ON`; set either to `OFF` to skip them. The test
suite pulls in [doctest](https://github.com/doctest/doctest) via
`FetchContent`.

## Repository layout

```
include/niches/   public headers - the entire library (header-only)
tests/            doctest-based test suite
examples/         runnable, narrated demos of each public type
cmake/            CMake package-config template used by `install()`
```

## License

MIT — see [LICENSE](LICENSE).
