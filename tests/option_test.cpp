#include <doctest/doctest.h>

#include <cstddef>
#include <type_traits>
#include <utility>

#include "niches/niches.hpp"

namespace {

    struct NoNiche {
        int a;
        int b;
    };

    struct MoveOnly {
        int value;
        explicit MoveOnly(int v) : value(v) {
        }
        MoveOnly(const MoveOnly&) = delete;
        MoveOnly(MoveOnly&&) = default;
    };

    struct TrackInt {
        int value;
        explicit TrackInt(int v) : value(v) {
        }
        TrackInt(const TrackInt&) = default;
        TrackInt(TrackInt&&) = default;
        ~TrackInt() {
            ++destroyed;
        }
        static inline int destroyed = 0;
    };

    struct ThrowingMove {
        ThrowingMove() = default;
        ThrowingMove(ThrowingMove&&) noexcept(false) {
        }
    };

    struct NothrowMove {
        NothrowMove() = default;
        NothrowMove(NothrowMove&&) noexcept {
        }
    };

} // namespace

TEST_CASE("Option<T> falls back to a tagged bool when T has no niche") {
    using O = niches::Option<NoNiche>;
    CHECK_FALSE(O::is_niche_optimized);

    auto some = O(std::in_place, NoNiche{1, 2});
    CHECK(some.has_value());
    some.if_some([](NoNiche& n) {
        CHECK(n.a == 1);
        CHECK(n.b == 2);
    });

    auto none = O();
    CHECK_FALSE(none.has_value());
}

TEST_CASE("Option<T> is niche-optimized (zero extra bytes) when T has a niche") {
    using O = niches::Option<bool>;
    CHECK(O::is_niche_optimized);
    CHECK(sizeof(O) == sizeof(bool));

    auto some = O(std::in_place, true);
    CHECK(some.has_value());
    some.if_some([](bool& b) { CHECK(b == true); });

    auto none = O();
    CHECK_FALSE(none.has_value());
}

TEST_CASE("Niche<Option<T>> exposes a real niche in both the tagged and niche-optimized cases") {
    CHECK(niches::Niche<niches::Option<int>>::has_niche);

    // bool's own valid=[0,1]; nth_spare_value(inner, 0) = (1+1+0) mod 256 = 2,
    // so Option<bool>'s own niche extends valid to [0, 2] (one sentinel consumed).
    CHECK(niches::Niche<niches::Option<bool>>::has_niche);
    CHECK(niches::Niche<niches::Option<bool>>::range.valid_start == 0);
    CHECK(niches::Niche<niches::Option<bool>>::range.valid_end == 2);
    CHECK(niches::available(niches::Niche<niches::Option<bool>>::range) == 253);
}

TEST_CASE("Option<Option<T>> nests with zero overhead when the inner Option has a niche") {
    using OO = niches::Option<niches::Option<bool>>;
    CHECK(OO::is_niche_optimized);
    CHECK(sizeof(OO) == sizeof(bool));

    auto some = OO(std::in_place, niches::Option<bool>(std::in_place, false));
    CHECK(some.has_value());
    some.if_some([](niches::Option<bool>& inner) {
        CHECK(inner.has_value());
        inner.if_some([](bool& b) { CHECK(b == false); });
    });

    auto none = OO();
    CHECK_FALSE(none.has_value());
}

TEST_CASE("a struct containing an Option<T> member picks up a derived niche through the existing "
          "generic struct-derive path") {
    struct HasOption : niches::DeriveNiche {
        int payload;
        niches::Option<bool> maybe_flag;
    };
    CHECK(niches::Niche<HasOption>::has_niche);
    CHECK(niches::Niche<HasOption>::range.offset == offsetof(HasOption, maybe_flag));
}

TEST_CASE("Option<T> supports move for a move-only T") {
    using O = niches::Option<MoveOnly>;
    auto v = O(std::in_place, 7);
    v.if_some([](MoveOnly& m) { CHECK(m.value == 7); });
    auto moved = std::move(v);
    moved.if_some([](MoveOnly& m) { CHECK(m.value == 7); });
}

TEST_CASE("Option<T> is conditionally copyable, mirroring T's own copyability") {
    static_assert(std::is_copy_constructible_v<niches::Option<int>>);
    static_assert(!std::is_copy_constructible_v<niches::Option<MoveOnly>>);

    auto a = niches::Option<int>(std::in_place, 5);
    auto b = a; // copy
    CHECK(b.has_value());
    b.if_some([](int& i) { CHECK(i == 5); });
    CHECK(a.has_value());
    a.if_some([](int& i) { CHECK(i == 5); }); // a is untouched by copying from it
}

TEST_CASE("Option<T> destroys its value exactly once, and does not destroy anything when empty") {
    using O = niches::Option<TrackInt>;
    {
        auto v = O(std::in_place, 1);
        TrackInt::destroyed = 0;
    }
    CHECK(TrackInt::destroyed == 1);

    TrackInt::destroyed = 0;
    {
        auto v = O();
        (void)v;
    }
    CHECK(TrackInt::destroyed == 0);
}

TEST_CASE("Option<T>'s std::in_place_t constructor's noexcept honestly reflects only T's own "
          "construction - like Variant's own std::in_place_type_t<T> constructor, it does NOT "
          "need to also account for a move-out-on-return step a real constructor never takes") {
    // ThrowingMove's own (zero-arg, default) construction is nothrow -
    // only its MOVE throws, and this constructor never moves a
    // ThrowingMove anywhere: it builds Some<ThrowingMove> directly in
    // Inner's storage via Inner's own std::in_place_type_t<T>
    // constructor, no intermediate Option that then gets moved into
    // place. See Variant's own analogous test for the full reasoning.
    static_assert(!std::is_nothrow_move_constructible_v<niches::Option<ThrowingMove>>);
    static_assert(std::is_nothrow_move_constructible_v<niches::Option<NothrowMove>>);
    static_assert(noexcept(niches::Option<ThrowingMove>(std::in_place)));
    static_assert(noexcept(niches::Option<NothrowMove>(std::in_place)));

    struct ThrowingConstruct {
        explicit ThrowingConstruct(int) noexcept(false) {
        }
    };
    struct NothrowConstruct {
        explicit NothrowConstruct(int) noexcept {
        }
    };
    static_assert(!noexcept(niches::Option<ThrowingConstruct>(std::in_place, 1)));
    static_assert(noexcept(niches::Option<NothrowConstruct>(std::in_place, 1)));
}

TEST_CASE("Option<T&> holds a genuine reference, preserving referent identity through if_some() "
          "and is unconditionally copyable") {
    using O = niches::Option<int&>;
    static_assert(std::is_copy_constructible_v<O>);
    CHECK(sizeof(O) == sizeof(int*));

    int x = 42;
    auto some = O(std::in_place, x);
    CHECK(some.has_value());
    some.if_some([&](int& r) { CHECK(&r == &x); });

    some.if_some([](int& r) { r = 43; });
    CHECK(x == 43); // confirms it's a genuine reference, not a copy

    auto none = O();
    CHECK_FALSE(none.has_value());

    auto copy = some;
    copy.if_some([&](int& r) { CHECK(&r == &x); });
}

TEST_CASE("Option<T&&> holds a reference via the safe pattern (bind to a named local, then pass "
          "that)") {
    using O = niches::Option<int&&>;
    int y = 7;
    auto some = O(std::in_place, std::move(y));
    CHECK(some.has_value());
    some.if_some([&](int& r) { CHECK(&r == &y); });
}

TEST_CASE("Niche<Option<T&>> and Niche<Option<T&&>> correctly report NO remaining niche - a "
          "reference's only spare bit pattern (a null pointer) is exactly the one Option's own "
          "None state already consumes, leaving nothing left over for further nesting") {
    // This corrects a real latent bug in this library's own previous
    // hand-written Niche<Option<T&>>/Niche<Option<T&&>> specializations,
    // caught by rebuilding Option<T> on top of Variant<Some<T>, None>
    // instead: the old formula just copied Niche<T&>'s own range verbatim
    // (valid=[1, all_ones_mask]), which describes what bit patterns a
    // BARE T& can hold - it did not account for Option<T&> itself already
    // spending that reference's one spare pattern (null) to represent
    // None. A struct nesting further on top of that stale "has_niche"
    // claim would have silently collided its own sentinel with Option's
    // None state. Compare with Niche<Option<bool>> just above: bool has
    // 254 spare patterns, Option<bool> consumes 1 for None and correctly
    // exposes the remaining 253 - a reference only ever has exactly 1
    // spare pattern to begin with (null), so consuming it for None
    // correctly leaves exactly 0.
    CHECK_FALSE(niches::Niche<niches::Option<int&>>::has_niche);
    CHECK_FALSE(niches::Niche<niches::Option<int&&>>::has_niche);
}

TEST_CASE("a struct containing an Option<T&> member does NOT pick up a derived niche, since "
          "Option<T&> itself has none left (see the test above)") {
    struct HasOptionRef : niches::DeriveNiche {
        int payload;
        niches::Option<int&> maybe_ref;
    };
    CHECK_FALSE(niches::Niche<HasOptionRef>::has_niche);
}

TEST_CASE("Some<T>::operator*() derefs to the wrapped value, both mutably and const") {
    niches::Some<int> s(42);
    CHECK(*s == 42);
    *s = 43;
    CHECK(s.inner == 43);

    const niches::Some<int>& cs = s;
    CHECK(*cs == 43);

    int x = 7;
    niches::Some<int&> sr(x);
    *sr = 8;
    CHECK(x == 8);
}

TEST_CASE("Option<T>::match() returns a unified value from either the some_fn or none_fn branch") {
    auto some = niches::Option<int>(std::in_place, 10);
    auto r1 = some.match([](int& i) { return i * 2; }, [] { return -1; });
    CHECK(r1 == 20);

    auto none = niches::Option<int>();
    auto r2 = none.match([](int& i) { return i * 2; }, [] { return -1; });
    CHECK(r2 == -1);

    const auto& csome = some;
    auto r3 = csome.match([](const int& i) { return i * 2; }, [] { return -1; });
    CHECK(r3 == 20);
}

TEST_CASE("Option<T>::if_some() with an else branch mirrors Rust's if-let-else, unified return "
          "type across both branches") {
    auto some = niches::Option<int>(std::in_place, 10);
    auto r1 = some.if_some([](int& i) { return i + 1; }, [] { return -1; });
    CHECK(r1 == 11);

    auto none = niches::Option<int>();
    auto r2 = none.if_some([](int& i) { return i + 1; }, [] { return -1; });
    CHECK(r2 == -1);
}

TEST_CASE("Option<T>::match() && moves a plain value T out of storage, both via std::move(opt) "
          "and a temporary, and correctly no-ops on None") {
    auto opt = niches::Option<MoveOnly>(std::in_place, 42);
    auto r = std::move(opt).match([](MoveOnly&& mo) { return MoveOnly(std::move(mo)).value; },
                                  [] { return -1; });
    CHECK(r == 42);

    auto r2 = niches::Option<MoveOnly>(std::in_place, 7)
                  .match([](MoveOnly&& mo) { return mo.value; }, [] { return -1; });
    CHECK(r2 == 7);

    auto none = niches::Option<MoveOnly>();
    auto r3 = std::move(none).match([](MoveOnly&& mo) { return mo.value; }, [] { return -1; });
    CHECK(r3 == -1);
}

TEST_CASE("Option<T&>::match() && leaves the reference unmoved - the same referent, since Option "
          "never owned it") {
    int x = 99;
    auto opt = niches::Option<int&>(std::in_place, x);
    auto r = std::move(opt).match([&](int& r) { return &r == &x ? 1 : 0; }, [] { return -1; });
    CHECK(r == 1);
}

TEST_CASE("Option<T>::if_some() && moves a plain value T, with and without an else branch") {
    auto opt = niches::Option<MoveOnly>(std::in_place, 55);
    int taken = -1;
    std::move(opt).if_some([&](MoveOnly&& mo) { taken = mo.value; });
    CHECK(taken == 55);

    auto none = niches::Option<MoveOnly>();
    auto r = std::move(none).if_some([](MoveOnly&& mo) { return mo.value; }, [] { return -1; });
    CHECK(r == -1);
}
