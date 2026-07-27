// A tour of niches::Option<T> - a niche-aware "maybe a T", built as a
// peer to Variant rather than on top of it. Build and run this target
// to see how compactly it can represent "value or nothing."
#include "niches/niches.hpp"

#include <cstdio>

namespace {
    void section(const char* title) {
        std::printf("\n=== %s ===\n", title);
    }
} // namespace

int main() {
    section("Option<bool> costs zero extra bytes - 'empty' reuses one of bool's own spare "
            "patterns");
    std::printf("  sizeof(bool) = %zu\n", sizeof(bool));
    std::printf("  sizeof(Option<bool>) = %zu (is_niche_optimized = %d)\n",
                sizeof(niches::Option<bool>), (int)niches::Option<bool>::is_niche_optimized);

    auto some = niches::Option<bool>::create(true);
    auto none = niches::Option<bool>::empty();
    std::printf("  some.has_value() = %d, some.get() = %d\n", (int)some.has_value(),
                (int)some.get());
    std::printf("  none.has_value() = %d\n", (int)none.has_value());

    section("Option<int> falls back to a tagged bool - int has no niche of its own");
    std::printf("  sizeof(Option<int>) = %zu (is_niche_optimized = %d)\n",
                sizeof(niches::Option<int>), (int)niches::Option<int>::is_niche_optimized);

    section("Option<Option<T>> nests for free when the inner type has a niche");
    std::printf("  sizeof(Option<Option<bool>>) = %zu\n",
                sizeof(niches::Option<niches::Option<bool>>));

    section("Option<T&>: a niche-aware optional reference, pointer-sized");
    int x = 5;
    auto maybe_ref = niches::Option<int&>::create(x);
    std::printf("  sizeof(Option<int&>) = %zu, sizeof(void*) = %zu\n", sizeof(niches::Option<int&>),
                sizeof(void*));
    maybe_ref.get() = 99;
    std::printf("  x = %d (mutated through the Option's own reference)\n", x);

    auto no_ref = niches::Option<int&>::empty();
    std::printf("  no_ref.has_value() = %d\n", (int)no_ref.has_value());

    section("try your own type here");
    // using MyOption = niches::Option<...>;

    return 0;
}
