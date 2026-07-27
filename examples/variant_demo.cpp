// A tour of niches::Variant<Ts...> - a tagged union that, whenever
// possible, drops its discriminant entirely and reuses a spare bit
// pattern from one of its own alternatives instead. Build and run this
// target to see the numbers; the headline examples are the sizeof
// comparison below and the T&/T&& alternative support.
#include "niches/niches.hpp"

#include <cstdio>
#include <utility>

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

    auto v = PointOrInt::create<Point>(Point{1.0, 2.0, true});
    std::printf("  holds<Point>() = %d\n", v.holds<Point>());
    if (auto p = v.get<Point>(); p.has_value()) {
        std::printf("  Point{%.1f, %.1f, %d}\n", p.get().x, p.get().y, (int)p.get().valid);
    }

    section("get<T>() on the wrong alternative returns an empty Option - no assert, no UB");
    auto wrong = v.get<int>();
    std::printf("  v.get<int>().has_value() = %d (v actually holds a Point)\n", wrong.has_value());

    section("Variant<Ts...> can hold a genuine reference alternative");
    int counter = 10;
    using RefOrDouble = niches::Variant<int&, double>;
    auto rv = RefOrDouble::create<int&>(counter);
    rv.get<int&>().get() = 41;
    std::printf("  counter = %d (mutated through the Variant's own reference)\n", counter);

    section("emplace construction: build a payload in place, with any constructor arguments");
    using PointOrTag = niches::Variant<Point, bool>;
    auto emplaced = PointOrTag::create<Point>(3.0, 4.0, false);
    std::printf("  emplaced.get<Point>().get().x = %.1f\n", emplaced.get<Point>().get().x);

    section("try your own combination here");
    // using MyVariant = niches::Variant<...>;

    return 0;
}
