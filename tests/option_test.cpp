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

    auto some = O::create(NoNiche{1, 2});
    CHECK(some.has_value());
    CHECK(some.get().a == 1);
    CHECK(some.get().b == 2);

    auto none = O::empty();
    CHECK_FALSE(none.has_value());
}

TEST_CASE("Option<T> is niche-optimized (zero extra bytes) when T has a niche") {
    using O = niches::Option<bool>;
    CHECK(O::is_niche_optimized);
    CHECK(sizeof(O) == sizeof(bool));

    auto some = O::create(true);
    CHECK(some.has_value());
    CHECK(some.get() == true);

    auto none = O::empty();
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

    auto some = OO::create(niches::Option<bool>::create(false));
    CHECK(some.has_value());
    CHECK(some.get().has_value());
    CHECK(some.get().get() == false);

    auto none = OO::empty();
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
    auto v = O::create(7);
    CHECK(v.get().value == 7);
    auto moved = std::move(v);
    CHECK(moved.get().value == 7);
}

TEST_CASE("Option<T> is conditionally copyable, mirroring T's own copyability") {
    static_assert(std::is_copy_constructible_v<niches::Option<int>>);
    static_assert(!std::is_copy_constructible_v<niches::Option<MoveOnly>>);

    auto a = niches::Option<int>::create(5);
    auto b = a; // copy
    CHECK(b.has_value());
    CHECK(b.get() == 5);
    CHECK(a.has_value());
    CHECK(a.get() == 5); // a is untouched by copying from it
}

TEST_CASE("Option<T> destroys its value exactly once, and does not destroy anything when empty") {
    using O = niches::Option<TrackInt>;
    {
        auto v = O::create(1);
        TrackInt::destroyed = 0;
    }
    CHECK(TrackInt::destroyed == 1);

    TrackInt::destroyed = 0;
    {
        auto v = O::empty();
        (void)v;
    }
    CHECK(TrackInt::destroyed == 0);
}

TEST_CASE("Option<T>::create noexcept honestly reflects both T's construction and Option's own "
          "move constructor") {
    static_assert(!std::is_nothrow_move_constructible_v<niches::Option<ThrowingMove>>);
    static_assert(std::is_nothrow_move_constructible_v<niches::Option<NothrowMove>>);
    static_assert(!noexcept(niches::Option<ThrowingMove>::create()));
    static_assert(noexcept(niches::Option<NothrowMove>::create()));
}

TEST_CASE("Option<T&> holds a genuine reference, preserving referent identity through get() and "
          "is unconditionally copyable") {
    using O = niches::Option<int&>;
    static_assert(std::is_copy_constructible_v<O>);
    CHECK(sizeof(O) == sizeof(int*));

    int x = 42;
    auto some = O::create(x);
    CHECK(some.has_value());
    CHECK(&some.get() == &x);

    some.get() = 43;
    CHECK(x == 43); // confirms it's a genuine reference, not a copy

    auto none = O::empty();
    CHECK_FALSE(none.has_value());

    auto copy = some;
    CHECK(&copy.get() == &x);
}

TEST_CASE("Option<T&&> holds a reference via the safe pattern (bind to a named local, then pass "
          "that)") {
    using O = niches::Option<int&&>;
    int y = 7;
    auto some = O::create(std::move(y));
    CHECK(some.has_value());
    CHECK(&some.get() == &y);
}

TEST_CASE("Niche<Option<T&>> and Niche<Option<T&&>> expose the non-null pointer niche, same shape "
          "as Niche<NonNull<T>>") {
    CHECK(niches::Niche<niches::Option<int&>>::has_niche);
    CHECK(niches::Niche<niches::Option<int&>>::range.width == sizeof(int*));
    CHECK(niches::Niche<niches::Option<int&&>>::has_niche);
    CHECK(niches::Niche<niches::Option<int&&>>::range.width == sizeof(int*));
}

TEST_CASE("a struct containing an Option<T&> member picks up a derived niche through the existing "
          "generic struct-derive path") {
    struct HasOptionRef : niches::DeriveNiche {
        int payload;
        niches::Option<int&> maybe_ref;
    };
    CHECK(niches::Niche<HasOptionRef>::has_niche);
    CHECK(niches::Niche<HasOptionRef>::range.offset == offsetof(HasOptionRef, maybe_ref));
}
