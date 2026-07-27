// A tour of niches::Option<T> - a niche-aware "maybe a T", built as a
// thin wrapper around Variant<Some<T>, None>. Build and run this target
// to see how compactly it can represent "value or nothing," and how
// match()/if_some() read it out without ever risking the assert-gated
// escape hatch this library used to require.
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

    auto some = niches::Option<bool>(std::in_place, true);
    auto none = niches::Option<bool>();
    some.if_some(
        [](bool& b) { std::printf("  some.has_value() = 1, some's value = %d\n", (int)b); });
    std::printf("  none.has_value() = %d\n", (int)none.has_value());

    section("Option<int> falls back to a tagged bool - int has no niche of its own");
    std::printf("  sizeof(Option<int>) = %zu (is_niche_optimized = %d)\n",
                sizeof(niches::Option<int>), (int)niches::Option<int>::is_niche_optimized);

    section("Option<Option<T>> nests for free when the inner type has a niche");
    std::printf("  sizeof(Option<Option<bool>>) = %zu\n",
                sizeof(niches::Option<niches::Option<bool>>));

    section("Option<T&>: a niche-aware optional reference, pointer-sized");
    int x = 5;
    auto maybe_ref = niches::Option<int&>(std::in_place, x);
    std::printf("  sizeof(Option<int&>) = %zu, sizeof(void*) = %zu\n", sizeof(niches::Option<int&>),
                sizeof(void*));
    maybe_ref.if_some([](int& r) { r = 99; });
    std::printf("  x = %d (mutated through the Option's own reference)\n", x);

    auto no_ref = niches::Option<int&>();
    std::printf("  no_ref.has_value() = %d\n", (int)no_ref.has_value());

    section("match() reads Some/None with a closure for each, returning a unified value - the "
            "primary, assert-free way to get a value out");
    auto describe = [](niches::Option<int>& opt) {
        return opt.match([](int& i) { return i; }, [] { return -1; });
    };
    auto some_int = niches::Option<int>(std::in_place, 7);
    auto none_int = niches::Option<int>();
    std::printf("  some_int.match(...) = %d, none_int.match(...) = %d\n", describe(some_int),
                describe(none_int));

    section("if_some() with an else branch mirrors Rust's `if let Some(x) = opt { ... } else { "
            "... }`");
    auto doubled = some_int.if_some([](int& i) { return i * 2; }, [] { return 0; });
    std::printf("  some_int.if_some(double, else 0) = %d\n", doubled);

    section("try your own type here");
    // using MyOption = niches::Option<...>;

    return 0;
}
