#include <doctest/doctest.h>

#include <cstddef>
#include <type_traits>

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

    // A user-declared destructor (even an empty one) makes a type not
    // trivially copyable, without needing any real resource-owning
    // semantics - enough to exercise the opt-in gate.
    struct NonTrivialNotOptedIn {
        int payload;
        bool flag;
        ~NonTrivialNotOptedIn() {
        }
    };

    struct NonTrivialOptedInViaTag : niches::DeriveNiche {
        int payload;
        bool flag;
        ~NonTrivialOptedInViaTag() {
        }
    };

    struct NonTrivialOptedInViaTrait {
        int payload;
        bool flag;
        ~NonTrivialOptedInViaTrait() {
        }
    };

    struct BaseWithNiche {
        bool flag;
    };

    struct DerivedFromNiche : BaseWithNiche {
        int payload;
    };

    struct BaseA {
        bool flag;
    };

    struct BaseB {
        int number;
    };

    struct MultiBaseDerived : BaseA, BaseB {
        char tail;
    };

    struct VBaseWithNiche {
        bool flag;
    };

    // virtual inheritance alone already makes this non-trivially-copyable
    // (confirmed empirically - copying a virtual base needs runtime vtable
    // info), so it needs DeriveNiche to be considered for derivation at all.
    struct VirtualDerivedNoOtherNiche : virtual VBaseWithNiche, niches::DeriveNiche {
        int payload;
    };

} // namespace

// Simulates opting in a type you don't own (can't add a DeriveNiche base
// to it) by specializing the trait directly instead.
namespace niches {
    template <> struct AllowNicheDerivation<NonTrivialOptedInViaTrait> {
        static constexpr bool value = true;
    };
} // namespace niches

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

TEST_CASE("Niche<T> refuses non-trivially-copyable types that haven't opted in") {
    CHECK_FALSE(std::is_trivially_copyable_v<NonTrivialNotOptedIn>);
    CHECK_FALSE(niches::AllowNicheDerivation<NonTrivialNotOptedIn>::value);
    CHECK_FALSE(niches::Niche<NonTrivialNotOptedIn>::has_niche);
}

TEST_CASE("Niche<T> derives for a non-trivially-copyable type opted in via DeriveNiche") {
    CHECK_FALSE(std::is_trivially_copyable_v<NonTrivialOptedInViaTag>);
    CHECK(niches::AllowNicheDerivation<NonTrivialOptedInViaTag>::value);
    CHECK(niches::Niche<NonTrivialOptedInViaTag>::has_niche);
    CHECK(niches::Niche<NonTrivialOptedInViaTag>::range.offset ==
          offsetof(NonTrivialOptedInViaTag, flag));
}

TEST_CASE("Niche<T> derives for a non-trivially-copyable type opted in via AllowNicheDerivation") {
    CHECK_FALSE(std::is_trivially_copyable_v<NonTrivialOptedInViaTrait>);
    CHECK(niches::AllowNicheDerivation<NonTrivialOptedInViaTrait>::value);
    CHECK(niches::Niche<NonTrivialOptedInViaTrait>::has_niche);
    CHECK(niches::Niche<NonTrivialOptedInViaTrait>::range.offset ==
          offsetof(NonTrivialOptedInViaTrait, flag));
}

TEST_CASE("Niche<T> derives from a niche-bearing non-virtual base") {
    // DerivedFromNiche isn't standard-layout (both it and BaseWithNiche
    // declare their own data members), so offsetof() on the inherited
    // `flag` isn't well-defined here - checking width is enough to prove
    // the base's niche was actually found, not just that has_niche is true
    // by accident.
    CHECK(niches::Niche<DerivedFromNiche>::has_niche);
    CHECK(niches::Niche<DerivedFromNiche>::range.width == sizeof(bool));
}

TEST_CASE("Niche<T> finds a niche among multiple bases") {
    CHECK(niches::Niche<MultiBaseDerived>::has_niche);
    CHECK(niches::Niche<MultiBaseDerived>::range.width == sizeof(bool));
}

TEST_CASE("Niche<T> never treats a virtual base as a niche candidate") {
    CHECK_FALSE(std::is_trivially_copyable_v<VirtualDerivedNoOtherNiche>);
    CHECK(niches::AllowNicheDerivation<VirtualDerivedNoOtherNiche>::value);
    // VBaseWithNiche itself genuinely has a niche, and this type is opted
    // in - but the virtual base's offset can't be trusted (see find_niche's
    // comment), so it must never be picked as a candidate. With no other
    // niche-bearing member, this must come back false, not a wrong offset.
    CHECK_FALSE(niches::Niche<VirtualDerivedNoOtherNiche>::has_niche);
}
