// A tour of niches::Niche<T> - how the library figures out, at compile
// time, which bit patterns a type can never legally hold, and reuses
// them as a free discriminant elsewhere. Build and run this target to
// see the numbers for yourself; add your own types in the last section
// and see what happens.
#include "niches/niches.hpp"

#include <array>
#include <cstdio>
#include <functional>

namespace {
    void section(const char* title) {
        std::printf("\n=== %s ===\n", title);
    }

    void report(const char* label, bool has_niche) {
        std::printf("  %-32s has_niche = %s\n", label, has_niche ? "true" : "false");
    }
} // namespace

int main() {
    section("Plain types have no niche - every bit pattern is a legal value");
    report("int", niches::Niche<int>::has_niche);
    report("char", niches::Niche<char>::has_niche);

    section("bool has exactly one real niche: any byte other than 0 or 1");
    report("bool", niches::Niche<bool>::has_niche);
    if constexpr (niches::Niche<bool>::has_niche) {
        auto range = niches::Niche<bool>::range;
        std::printf("  valid = [%llu, %llu], width = %zu byte(s)\n",
                    (unsigned long long)range.valid_start, (unsigned long long)range.valid_end,
                    range.width);
    }

    section("NonZero<T>/NonNull<T>: hand-written wrappers with an explicit niche");
    auto n = niches::NonZero<int>::create(42);
    std::printf("  NonZero<int>::create(42).get() = %d\n", n.get());
    report("NonZero<int>", niches::Niche<niches::NonZero<int>>::has_niche);

    int value = 7;
    auto np = niches::NonNull<int>::create(&value);
    std::printf("  NonNull<int>::create(&value).get() = %p\n", (void*)np.get());
    report("NonNull<int>", niches::Niche<niches::NonNull<int>>::has_niche);

    section("struct-derive: a niche-bearing member gives the whole struct a niche, "
            "automatically");
    struct Point3D {
        double x, y, z;
        bool valid;
    };
    report("Point3D (contains a bool)", niches::Niche<Point3D>::has_niche);
    std::printf("  sizeof(Point3D) = %zu, niche offset = %zu\n", sizeof(Point3D),
                niches::Niche<Point3D>::range.offset);

    section("cv-qualification, arrays, and references also get a niche");
    report("const bool", niches::Niche<const bool>::has_niche);
    report("bool[4]", niches::Niche<bool[4]>::has_niche);
    report("std::array<bool, 4>", niches::Niche<std::array<bool, 4>>::has_niche);
    report("int&", niches::Niche<int&>::has_niche);
    report("std::reference_wrapper<int>", niches::Niche<std::reference_wrapper<int>>::has_niche);

    section("try your own type here");
    // struct MyType { ... };
    // report("MyType", niches::Niche<MyType>::has_niche);

    return 0;
}
