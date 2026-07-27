// A tour of niches::Variant<Ts...> - a tagged union that, whenever
// possible, drops its discriminant entirely and reuses a spare bit
// pattern from one of its own alternatives instead. Build and run this
// target to see the numbers; the headline examples are the sizeof
// comparison below, match()/if_let() as the safe way to read a payload,
// and the T&/T&& alternative support.
#include "niches/niches.hpp"

#include <cstdio>

namespace {
    void section(const char* title) {
        std::printf("\n=== %s ===\n", title);
    }
} // namespace

struct Point {
    double x, y;
    bool valid;
};

// What you'd write by hand without niche optimization - an explicit
// tag alongside the union, always paying for both.
struct NaiveTaggedUnion {
    std::size_t tag;
    union {
        Point p;
        int i;
    };
};

int main() {
    section("Variant<Point, int> drops its discriminant entirely - Point's own 'valid' "
            "bool donates a spare pattern");
    using PointOrInt = niches::Variant<Point, int>;
    std::printf("  sizeof(Point) = %zu\n", sizeof(Point));
    std::printf("  sizeof(Variant<Point, int>) = %zu (is_niche_optimized = %d)\n",
                sizeof(PointOrInt), (int)PointOrInt::is_niche_optimized);
    std::printf("  sizeof(a hand-rolled tagged union) = %zu\n", sizeof(NaiveTaggedUnion));

    auto v = PointOrInt(std::in_place_type<Point>, Point{1.0, 2.0, true});
    std::printf("  holds<Point>() = %d\n", v.holds<Point>());
    v.if_let<Point>(
        [](Point& p) { std::printf("  Point{%.1f, %.1f, %d}\n", p.x, p.y, (int)p.valid); });

    section("if_let<T>() on the wrong alternative silently does nothing - no assert, no UB");
    bool fired = false;
    v.if_let<int>([&](int&) { fired = true; });
    std::printf("  if_let<int>() fired = %d (v actually holds a Point)\n", (int)fired);

    section("match() dispatches across every alternative at once, closure-per-type, and returns a "
            "unified value");
    auto description =
        v.match([](Point& p) { return p.valid ? "a valid Point" : "an invalid Point"; },
                [](int&) { return "an int"; });
    std::printf("  v.match(...) = %s\n", description);

    section("Variant<Ts...> can hold a genuine reference alternative");
    int counter = 10;
    using RefOrDouble = niches::Variant<int&, double>;
    auto rv = RefOrDouble(std::in_place_type<int&>, counter);
    rv.if_let<int&>([](int& r) { r = 41; });
    std::printf("  counter = %d (mutated through the Variant's own reference)\n", counter);

    section("emplace construction: build a payload in place, with any constructor arguments");
    using PointOrTag = niches::Variant<Point, bool>;
    auto emplaced = PointOrTag(std::in_place_type<Point>, 3.0, 4.0, false);
    std::move(emplaced).if_let<Point>(
        [](Point&& p) { std::printf("  emplaced Point.x = %.1f\n", p.x); });

    section("a single-alternative Variant<T> always drops its discriminant entirely, even when "
            "T has no niche of its own - there's only one possible state, so there's nothing to "
            "discriminate regardless");
    using SoloInt = niches::Variant<int>;
    std::printf("  sizeof(int) = %zu, sizeof(Variant<int>) = %zu (is_niche_optimized = %d)\n",
                sizeof(int), sizeof(SoloInt), (int)SoloInt::is_niche_optimized);

    section("try your own combination here");
    // using MyVariant = niches::Variant<...>;

    return 0;
}
