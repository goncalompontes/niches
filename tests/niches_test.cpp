#include <doctest/doctest.h>

#include <cstddef>

#include "niches/niches.hpp"

namespace {

    struct NoNiche {
        int a;
        int b;
    };

    struct HasNiche {
        int payload;
        bool flag;
    };

    struct Inner {
        bool flag;
    };

    struct Outer {
        int payload;
        Inner inner;
    };

    struct PrivateNiche {
        public:
        int payload;

        private:
        bool flag;
    };

    class AllPrivate {
        int payload;
        bool flag;
    };

} // namespace

TEST_CASE("Niche<T> reports no niche by default") {
    CHECK_FALSE(niches::Niche<int>::has_niche);
    CHECK_FALSE(niches::Niche<NoNiche>::has_niche);
}

TEST_CASE("Niche<bool> claims the one spare byte value") {
    CHECK(niches::Niche<bool>::has_niche);
    CHECK(niches::Niche<bool>::range.offset == 0);
    CHECK(niches::Niche<bool>::range.width == sizeof(bool));
    CHECK(niches::Niche<bool>::range.valid_start == 0);
    CHECK(niches::Niche<bool>::range.valid_end == 1);
}

TEST_CASE("NonZero<T> stores and returns its value") {
    auto n = niches::NonZero<int>::create(5);
    CHECK(n.get() == 5);
}

TEST_CASE("Niche<NonZero<T>> excludes exactly the all-zero bit pattern") {
    CHECK(niches::Niche<niches::NonZero<int>>::has_niche);
    auto range = niches::Niche<niches::NonZero<int>>::range;
    CHECK(range.width == sizeof(int));
    CHECK(range.valid_start == 1);
    CHECK(range.valid_end == niches::all_ones_mask(sizeof(int)));
}

TEST_CASE("NonNull<T> stores and returns its pointer") {
    auto value = 7;
    auto n = niches::NonNull<int>::create(&value);
    CHECK(n.get() == &value);
}

TEST_CASE("Niche<NonNull<T>> excludes exactly the null pointer value") {
    CHECK(niches::Niche<niches::NonNull<int>>::has_niche);
    auto range = niches::Niche<niches::NonNull<int>>::range;
    CHECK(range.width == sizeof(int*));
    CHECK(range.valid_start == 0);
    CHECK(range.valid_end == 0);
}

TEST_CASE("Niche<T> derives from a niche-bearing member for aggregate types") {
    CHECK(niches::Niche<HasNiche>::has_niche);
    CHECK(niches::Niche<HasNiche>::range.offset == offsetof(HasNiche, flag));
    CHECK(niches::Niche<HasNiche>::range.width == sizeof(bool));
}

TEST_CASE("Niche<T> propagates transitively through a nested struct") {
    CHECK(niches::Niche<Inner>::has_niche);
    CHECK(niches::Niche<Inner>::range.offset == offsetof(Inner, flag));

    CHECK(niches::Niche<Outer>::has_niche);
    auto expected_offset = offsetof(Outer, inner) + offsetof(Inner, flag);
    CHECK(niches::Niche<Outer>::range.offset == expected_offset);
    CHECK(niches::Niche<Outer>::range.width == sizeof(bool));
}

TEST_CASE("Niche<T> reports no niche when no member has one") {
    CHECK_FALSE(niches::Niche<NoNiche>::has_niche);
}

TEST_CASE("Niche<T> derives from private/protected members too") {
    // offsetof() on a private member isn't legal from here either (same
    // access rule reflection respects unless told not to), so this only
    // checks what's actually observable from outside the class - but that's
    // enough to prove the private member was found and used, not skipped.
    CHECK(niches::Niche<PrivateNiche>::has_niche);
    CHECK(niches::Niche<PrivateNiche>::range.width == sizeof(bool));
    CHECK(niches::Niche<PrivateNiche>::range.valid_start == 0);
    CHECK(niches::Niche<PrivateNiche>::range.valid_end == 1);

    CHECK(niches::Niche<AllPrivate>::has_niche);
    CHECK(niches::Niche<AllPrivate>::range.width == sizeof(bool));
}
