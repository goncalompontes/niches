#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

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

    struct Custom {
        int a;
        double b;
    };

    // Explicit copy/move constructors alongside the destructor: without
    // them a user-declared destructor suppresses the implicit move
    // constructor, silently falling back to copy construction, which would
    // make destructor-count assertions below misleading (extra
    // copy-then-destroy cycles that have nothing to do with Variant's own
    // correctness).
    struct TrackInt {
        int value;
        explicit TrackInt(int v) : value(v) {
        }
        TrackInt(const TrackInt&) = default;
        TrackInt(TrackInt&&) = default;
        ~TrackInt() {
            ++int_destroyed;
        }
        static inline int int_destroyed = 0;
    };

    struct TrackBool {
        bool value;
        explicit TrackBool(bool v) : value(v) {
        }
        TrackBool(const TrackBool&) = default;
        TrackBool(TrackBool&&) = default;
        ~TrackBool() {
            ++bool_destroyed;
        }
        static inline int bool_destroyed = 0;
    };

    struct BigWithNiche {
        double a;
        double b;
        bool flag;
    };

    struct SmallAlt {
        int x;
    };

    struct NoNicheAtAll {
        int x;
        int y;
    };

    struct TinyAlt1 {
        char a;
    };
    struct TinyAlt2 {
        char a;
    };
    struct TinyAlt3 {
        char a;
    };

    // A hand-shaped layout with the niche sandwiched in the middle: 8 bytes
    // before, 1-byte niche, 7 bytes after. Deliberately reproduces the
    // fragmentation case from the design discussion - 15 non-niche bytes
    // exist in total, but not as one contiguous span.
    struct DonorWithMidNiche {
        char before[8];
        bool flag;
        char after[7];
    };

    struct TooBigToFitEitherSide {
        char data[12];
    };

    struct FitsExactlyBefore {
        char data[8];
    };

    struct BiggerPayload1 {
        int x, y, z;
    };
    struct BiggerPayload2 {
        char c[3];
    };
    struct BiggerNoNiche {
        int a;
        double b;
    };
    // Unambiguously the largest of this group, so donor selection here
    // isn't confused by an accidental tie with BiggerNoNiche.
    struct BiggerWithNiche {
        double a, b, c;
        bool flag;
    };

    // A single-alternative Variant: donor_index<T>() trivially picks the
    // only alternative, with nothing else to reserve a sentinel for.
    struct SoloAlt {
        int x;
        bool flag;
    };

    // flag sits at offset 0 here (nothing precedes it), so nothing can
    // ever fit *before* the niche - only the "place it after" branch of
    // fits_around_niche/payload_offset can apply to any sibling.
    struct NicheAtStart {
        bool flag;
        double payload;
    };
    struct AfterAlt {
        char c[10];
    };

    // A donor whose niche field is wider than one byte (NonZero<int16_t>
    // is 2 bytes), embedded in a struct big enough to leave room for a
    // sibling around it - exercises multi-byte niche tag read/write.
    struct WithNonZero16 {
        niches::NonZero<std::int16_t> nz;
        char pad[6];
    };
    struct SixByteAlt {
        char c[6];
    };

} // namespace

// Simulates opting in a type you don't own (can't add a DeriveNiche base
// to it) by specializing the trait directly instead.
namespace niches {
    template <> struct AllowNicheDerivation<NonTrivialOptedInViaTrait> {
        static constexpr bool value = true;
    };
} // namespace niches

// A lighter-weight fuzz-style sweep: rather than a handful of
// hand-picked type combinations, build a small but deliberately diverse
// pool of "probe" types (varying size, alignment, niche presence,
// niche position, niche width, and nesting) and mechanically exercise
// every pairwise Variant<A, B> combination from it, plus a curated set
// of 3-way and 4-way ones. This is driven entirely by template
// metaprogramming - no actual randomness - but serves the same purpose:
// catching a wrong assumption that only shows up for *some* shape of
// donor/niche/alternative, not the few shapes the hand-written tests
// above happen to already cover.
namespace fuzz_probes {
    // Every probe type here exposes:
    //   - static Self make(std::int64_t tag) - builds a distinguishable
    //     instance
    //   - .tag - read back to confirm the right value survived
    // regardless of the type's own size/alignment/niche shape, so one
    // generic harness can drive any combination of them uniformly.

    struct Tiny {
        std::uint8_t tag;
        static Tiny make(std::int64_t t) {
            return {static_cast<std::uint8_t>(t)};
        }
    };

    struct SmallNoNiche {
        std::int32_t tag;
        static SmallNoNiche make(std::int64_t t) {
            return {static_cast<std::int32_t>(t)};
        }
    };

    struct MediumNoNiche {
        std::int32_t tag;
        std::uint8_t filler[8]{};
        static MediumNoNiche make(std::int64_t t) {
            return {static_cast<std::int32_t>(t), {}};
        }
    };

    struct LargeNoNiche {
        std::int64_t tag;
        std::uint8_t filler[24]{};
        static LargeNoNiche make(std::int64_t t) {
            return {t, {}};
        }
    };

    // Niche at offset 0 - nothing can ever fit *before* it, only after.
    struct NicheAtFront {
        bool flag = true;
        std::int32_t tag;
        static NicheAtFront make(std::int64_t t) {
            return {true, static_cast<std::int32_t>(t)};
        }
    };

    // Niche at the very end - plenty of room before it, none after.
    struct NicheAtEnd {
        std::int32_t tag;
        bool flag = true;
        static NicheAtEnd make(std::int64_t t) {
            return {static_cast<std::int32_t>(t), true};
        }
    };

    // Niche sandwiched with room on both sides.
    struct NicheInMiddle {
        std::int32_t tag;
        bool flag = true;
        std::uint8_t filler[11]{};
        static NicheInMiddle make(std::int64_t t) {
            return {static_cast<std::int32_t>(t), true, {}};
        }
    };

    // A 4-byte-wide niche field (NonZero<int32_t>) rather than the
    // 1-byte bool-derived niches every other probe above uses.
    struct MultiByteNiche32 {
        niches::NonZero<std::int32_t> nz;
        std::int64_t tag;
        static MultiByteNiche32 make(std::int64_t t) {
            return {niches::NonZero<std::int32_t>(1), t};
        }
    };

    // A 2-byte-wide niche field, for yet another distinct width.
    struct MultiByteNiche16 {
        niches::NonZero<std::int16_t> nz;
        std::int64_t tag;
        static MultiByteNiche16 make(std::int64_t t) {
            return {niches::NonZero<std::int16_t>(1), t};
        }
    };

    // A niche reached through a nested Variant that itself stays
    // tagged (bool/int has no niche-optimizable donor) - its niche
    // comes from Gap 2's shrunk-discriminant mechanism, propagated
    // through struct-member derivation like any other leaf niche.
    struct NestedVariantNiche : niches::DeriveNiche {
        niches::Variant<bool, int> inner;
        std::int64_t tag;
        static NestedVariantNiche make(std::int64_t t) {
            return {{}, niches::Variant<bool, int>(std::in_place_type<bool>, true), t};
        }
    };

    // A niche reached through a nested Variant that *is*
    // niche-optimized (NicheAtEnd is the donor here), so the outer
    // struct's derived niche is the donor's own niche extended by one
    // consumed sentinel, not a synthesized discriminant.
    struct NestedNicheOptimizedVariant : niches::DeriveNiche {
        niches::Variant<NicheAtEnd, SmallNoNiche> inner;
        std::int64_t tag;
        static NestedNicheOptimizedVariant make(std::int64_t t) {
            return {{},
                    niches::Variant<NicheAtEnd, SmallNoNiche>(std::in_place_type<SmallNoNiche>,
                                                              SmallNoNiche{7}),
                    t};
        }
    };

    template <typename V, typename Active> void exercise_one(std::int64_t tag) {
        auto v = V(std::in_place_type<Active>, Active::make(tag));
        CHECK(v.template holds<Active>());
        using TagType = decltype(std::declval<Active>().tag);
        v.template if_let<Active>([&](Active& a) { CHECK(a.tag == static_cast<TagType>(tag)); });

        auto moved = std::move(v);
        CHECK(moved.template holds<Active>());
        moved.template if_let<Active>(
            [&](Active& a) { CHECK(a.tag == static_cast<TagType>(tag)); });
    }

    template <typename V, typename From, typename To> void check_move_assign_pair() {
        if constexpr (!std::is_same_v<From, To>) {
            auto a = V(std::in_place_type<From>, From::make(1));
            auto b = V(std::in_place_type<To>, To::make(2));
            a = std::move(b);
            CHECK(a.template holds<To>());
            using TagType = decltype(std::declval<To>().tag);
            a.template if_let<To>([](To& t) { CHECK(t.tag == static_cast<TagType>(2)); });
        }
    }

    template <typename V, typename From, typename... Ts> void check_move_assign_from() {
        (check_move_assign_pair<V, From, Ts>(), ...);
    }

    // Exercises every alternative of Variant<Ts...> as the active one
    // (construct/holds/get/move-construct), then every ordered pair of
    // (from, to) alternatives via move-assignment - so both what a
    // freshly-constructed Variant reports and what happens when it
    // transitions between every pair of alternatives gets checked, for
    // whatever combination of Ts... the caller instantiates this with.
    template <typename... Ts> void check_variant_combination() {
        using V = niches::Variant<Ts...>;

        // Real storage must actually match what VariantLayout decided:
        // no separate discriminant at all when niche-optimized (so
        // sizeof is exactly the donor's storage, alignment padding
        // aside), otherwise at least big enough for the largest
        // alternative regardless of how the tag ends up laid out.
        if constexpr (V::is_niche_optimized) {
            CHECK(sizeof(V) == niches::align_up(V::Layout::storage_size, V::Layout::storage_align));
        } else {
            CHECK(sizeof(V) >= V::Layout::storage_size);
        }

        std::int64_t counter = 0;
        (exercise_one<V, Ts>(counter++), ...);
        (check_move_assign_from<V, Ts, Ts...>(), ...);
    }

    using Pool = std::tuple<Tiny, SmallNoNiche, MediumNoNiche, LargeNoNiche, NicheAtFront,
                            NicheAtEnd, NicheInMiddle, MultiByteNiche32, MultiByteNiche16,
                            NestedVariantNiche, NestedNicheOptimizedVariant>;
    inline constexpr std::size_t pool_size = std::tuple_size_v<Pool>;

    template <std::size_t I, std::size_t J> void check_pair_ij() {
        if constexpr (I < J) {
            check_variant_combination<std::tuple_element_t<I, Pool>,
                                      std::tuple_element_t<J, Pool>>();
        }
    }

    template <std::size_t I, std::size_t... Js> void check_row(std::index_sequence<Js...>) {
        (check_pair_ij<I, Js>(), ...);
    }

    template <std::size_t... Is> void check_all_pairs(std::index_sequence<Is...>) {
        (check_row<Is>(std::make_index_sequence<pool_size>{}), ...);
    }
} // namespace fuzz_probes

TEST_CASE("Variant<Ts...> fuzz sweep: every pairwise combination from a diverse probe pool "
          "round-trips correctly") {
    // All C(11, 2) = 55 distinct pairs, covering every combination of
    // donor-vs-non-donor role, niche-optimized-vs-tagged fallback, and
    // niche position/width the pool can produce.
    fuzz_probes::check_all_pairs(std::make_index_sequence<fuzz_probes::pool_size>{});
}

TEST_CASE("Variant<Ts...> fuzz sweep: curated 3-way and 4-way combinations round-trip correctly") {
    using namespace fuzz_probes;
    check_variant_combination<Tiny, NicheAtFront, MultiByteNiche32>();
    check_variant_combination<SmallNoNiche, NicheAtEnd, NicheInMiddle>();
    check_variant_combination<LargeNoNiche, NestedVariantNiche, MultiByteNiche16>();
    check_variant_combination<NicheAtFront, NicheAtEnd, NestedNicheOptimizedVariant>();
    check_variant_combination<Tiny, SmallNoNiche, MediumNoNiche, LargeNoNiche>();
    check_variant_combination<NicheAtFront, NicheAtEnd, NicheInMiddle, MultiByteNiche32>();
    check_variant_combination<Tiny, MultiByteNiche32, NestedVariantNiche,
                              NestedNicheOptimizedVariant>();
}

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
    auto n = niches::NonZero<int>(5);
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
    auto n = niches::NonNull<int>(&value);
    CHECK(n.get() == &value);
}

TEST_CASE("Niche<NonNull<T>> excludes exactly the null pointer value") {
    CHECK(niches::Niche<niches::NonNull<int>>::has_niche);
    auto range = niches::Niche<niches::NonNull<int>>::range;
    CHECK(range.width == sizeof(int*));
    // valid_start/valid_end describe what's VALID (everything but null),
    // not what's excluded - {0, 0} would mean "only null is legal",
    // exactly backwards. Checking against all_ones_mask directly rather
    // than a second hardcoded literal, so this can't silently drift from
    // the same formula the implementation uses.
    CHECK(range.valid_start == 1);
    CHECK(range.valid_end == niches::all_ones_mask(sizeof(int*)));
}

TEST_CASE("Niche<const T>/Niche<volatile T>/Niche<const volatile T> forward transparently to the "
          "unqualified type's own niche") {
    CHECK(niches::Niche<const bool>::has_niche);
    CHECK(niches::Niche<const bool>::range.valid_end == 1);
    CHECK(niches::Niche<volatile bool>::has_niche);
    CHECK(niches::Niche<const volatile bool>::has_niche);
    // a type with no niche either way must still correctly report false,
    // not just happen to compile
    CHECK_FALSE(niches::Niche<const int>::has_niche);
}

TEST_CASE("Niche<T[N]> delegates to the element type's own niche, including through multiple "
          "array dimensions") {
    CHECK(niches::Niche<bool[4]>::has_niche);
    CHECK(niches::Niche<bool[4]>::range.offset == 0); // element 0 sits at the array's own offset
    // multi-dimensional: bool[3][4] is "array of 3 bool[4]"s, and
    // Niche<bool[4]> already exists, so this falls out for free with no
    // separate specialization needed.
    CHECK(niches::Niche<bool[3][4]>::has_niche);
    CHECK_FALSE(niches::Niche<int[4]>::has_niche);
}

TEST_CASE("Niche<std::array<T, N>> delegates to the element type's own niche, verified against "
          "std::array's own layout guarantee using only its public API") {
    CHECK(niches::Niche<std::array<bool, 4>>::has_niche);

    std::array<bool, 4> arr{};
    // Permanent regression check, not a one-time verification: confirms
    // the assumption Niche<std::array<T,N>> relies on (storage starts at
    // the array object's own address, same as a raw array) without
    // reflecting into any implementation-defined internals.
    CHECK(reinterpret_cast<const void*>(arr.data()) == reinterpret_cast<const void*>(&arr));
}

TEST_CASE("Niche<std::reference_wrapper<T>> excludes exactly the null pointer value, verified "
          "against its own layout using only its public API") {
    CHECK(niches::Niche<std::reference_wrapper<int>>::has_niche);
    CHECK(niches::Niche<std::reference_wrapper<int>>::range.width == sizeof(void*));

    int x = 5;
    std::reference_wrapper<int> rw(x);
    // Permanent regression check: confirms reference_wrapper is stored as
    // a plain pointer, without reflecting into its private internals.
    CHECK(reinterpret_cast<const void*>(&rw.get()) == *reinterpret_cast<int* const*>(&rw));
}

TEST_CASE("Niche<T&>/Niche<T&&> use sizeof(T*), not sizeof(T&), for their width - checked with a "
          "small referent, since the mistake hides for a pointer-sized one like double&") {
    CHECK(niches::Niche<int&>::has_niche);
    CHECK(niches::Niche<int&>::range.width == sizeof(void*));
    CHECK(niches::Niche<int&&>::has_niche);
    CHECK(niches::Niche<int&&>::range.width == sizeof(void*));
}

TEST_CASE("a struct member of reference type contributes a derived niche through the existing "
          "generic struct-derive path, discovered via reflection") {
    struct HasRefMember {
        int x;
        int& r;
        double y;
    };
    CHECK(std::is_trivially_copyable_v<HasRefMember>);
    CHECK(niches::Niche<HasRefMember>::has_niche);
    CHECK(niches::Niche<HasRefMember>::range.offset == offsetof(HasRefMember, r));
    CHECK(niches::Niche<HasRefMember>::range.width == sizeof(void*));
}

TEST_CASE("multiple reference members in one struct: first found wins, same convention as any "
          "other niche-bearing member") {
    struct MultiRefMembers {
        int& first;
        double& second;
    };
    CHECK(std::is_trivially_copyable_v<MultiRefMembers>);
    CHECK(niches::Niche<MultiRefMembers>::has_niche);
    CHECK(niches::Niche<MultiRefMembers>::range.offset == offsetof(MultiRefMembers, first));
}

TEST_CASE("a reference member alongside a virtual base still derives correctly, once opted in") {
    struct VBaseNoNiche {
        int payload;
    };
    struct WithVBaseAndRef : virtual VBaseNoNiche, niches::DeriveNiche {
        int& r;
        int payload;
    };
    // virtual inheritance alone makes this non-trivially-copyable, same
    // reasoning as VirtualDerivedNoOtherNiche above - needs DeriveNiche
    // to be considered for derivation at all.
    CHECK_FALSE(std::is_trivially_copyable_v<WithVBaseAndRef>);
    CHECK(niches::AllowNicheDerivation<WithVBaseAndRef>::value);
    CHECK(niches::Niche<WithVBaseAndRef>::has_niche);
    CHECK(niches::Niche<WithVBaseAndRef>::range.offset == offsetof(WithVBaseAndRef, r));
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

TEST_CASE("Variant<Ts...> holds and returns any one of several distinct payload types") {
    auto v1 = niches::Variant<bool, int, Custom>(std::in_place_type<int>, 42);
    CHECK(v1.holds<int>());
    CHECK(v1.index() == 1);
    v1.if_let<int>([](int& i) { CHECK(i == 42); });

    auto v2 = niches::Variant<bool, int, Custom>(std::in_place_type<bool>, true);
    CHECK(v2.holds<bool>());
    CHECK(v2.index() == 0);
    v2.if_let<bool>([](bool& b) { CHECK(b == true); });

    auto v3 = niches::Variant<bool, int, Custom>(std::in_place_type<Custom>, Custom{7, 3.14});
    CHECK(v3.holds<Custom>());
    CHECK(v3.index() == 2);
    v3.if_let<Custom>([](Custom& c) {
        CHECK(c.a == 7);
        CHECK(c.b == doctest::Approx(3.14));
    });
}

TEST_CASE("Variant<Ts...> move construction transfers the active alternative") {
    auto v1 = niches::Variant<bool, int, Custom>(std::in_place_type<Custom>, Custom{7, 3.14});
    auto v2 = std::move(v1);
    CHECK(v2.holds<Custom>());
    v2.if_let<Custom>([](Custom& c) { CHECK(c.a == 7); });
}

TEST_CASE("Variant<Ts...> destroys only its active alternative, exactly once") {
    using V = niches::Variant<TrackBool, TrackInt>;
    {
        auto v = V(std::in_place_type<TrackInt>, TrackInt(42));
        TrackInt::int_destroyed = 0;
        TrackBool::bool_destroyed = 0;
    } // v's own destructor runs here
    CHECK(TrackInt::int_destroyed == 1);
    CHECK(TrackBool::bool_destroyed == 0);
}

TEST_CASE("Variant<Ts...> move-assignment destroys the old alternative, not the new one") {
    using V = niches::Variant<TrackBool, TrackInt>;
    auto a = V(std::in_place_type<TrackBool>, TrackBool(true));
    auto b = V(std::in_place_type<TrackInt>, TrackInt(7));
    TrackInt::int_destroyed = 0;
    TrackBool::bool_destroyed = 0;

    a = std::move(b);
    // Only the old alternative (Bool) is destroyed here; the newly moved-in
    // Int is still alive in `a`.
    CHECK(TrackInt::int_destroyed == 0);
    CHECK(TrackBool::bool_destroyed == 1);
    CHECK(a.holds<TrackInt>());
    a.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 7); });
}

TEST_CASE("VariantLayout picks the largest alternative as donor") {
    using L = niches::VariantLayout<SmallAlt, BigWithNiche>;
    CHECK(L::donor == 1);
}

TEST_CASE("VariantLayout is niche-optimizable when the donor's niche has enough room") {
    using L = niches::VariantLayout<SmallAlt, BigWithNiche>;
    CHECK(L::niche_optimizable);
}

TEST_CASE("VariantLayout refuses optimization when the donor has no niche at all") {
    using L = niches::VariantLayout<SmallAlt, NoNicheAtAll>;
    CHECK_FALSE(L::niche_optimizable);
}

TEST_CASE("VariantLayout handles multiple non-donor alternatives sharing one niche") {
    using L = niches::VariantLayout<TinyAlt1, TinyAlt2, TinyAlt3, BigWithNiche>;
    CHECK(L::niche_optimizable);
}

TEST_CASE("VariantLayout correctly refuses a fragmented niche placement") {
    // 8 bytes before the niche, 7 after - 15 non-niche bytes total, but not
    // as one contiguous span. A 12-byte alternative needs one contiguous
    // span and fits in neither.
    CHECK(sizeof(DonorWithMidNiche) == 16);
    CHECK(niches::Niche<DonorWithMidNiche>::range.offset == 8);

    using LFail = niches::VariantLayout<TooBigToFitEitherSide, DonorWithMidNiche>;
    CHECK_FALSE(LFail::niche_optimizable);

    using LOk = niches::VariantLayout<FitsExactlyBefore, DonorWithMidNiche>;
    CHECK(LOk::niche_optimizable);
}

TEST_CASE("VariantLayout only ever searches the largest alternative for a niche") {
    // bool has a niche, but it's smaller than int, so it's never even
    // considered as donor - matches rustc's own primary heuristic (confirmed
    // against its actual source/PRs), not a gap unique to this
    // implementation. int (the donor) has no niche of its own, so this
    // correctly refuses, even though *some* alternative here has a niche.
    using L = niches::VariantLayout<bool, int>;
    CHECK(L::donor == 1);
    CHECK_FALSE(L::niche_optimizable);
}

TEST_CASE("VariantLayout refuses when a niche has enough VALUES but no BYTE SPACE") {
    // NonZero<int>'s niche field is its entire 4-byte size - there are zero
    // leftover bytes anywhere in the shared buffer for bool's own separate
    // payload, even though available()=1 is numerically enough for the one
    // other alternative. Confirms fits_around_niche is doing real,
    // necessary work beyond what an available()-only check would catch.
    using Donor = niches::NonZero<int>;
    constexpr auto niche = niches::Niche<Donor>::range;
    CHECK(niche.width == sizeof(Donor));
    CHECK(niches::available(niche) == 1);
    CHECK_FALSE(niches::fits_around_niche(sizeof(bool), alignof(bool), niche, sizeof(Donor)));

    using L = niches::VariantLayout<bool, Donor>;
    CHECK_FALSE(L::niche_optimizable);
}

TEST_CASE("VariantLayout handles a real 4-way mix of dataful alternatives") {
    using L = niches::VariantLayout<BiggerPayload1, BiggerPayload2, BiggerNoNiche, BiggerWithNiche>;
    CHECK(L::donor == 3);
    CHECK(L::niche_optimizable);
}

TEST_CASE("Variant<Ts...> nests correctly, and the outer Variant is itself niche-optimized") {
    using Inner = niches::Variant<bool, int>;
    using Outer = niches::Variant<Inner, BiggerWithNiche>;

    auto v = Outer(std::in_place_type<Inner>, Inner(std::in_place_type<bool>, true));
    CHECK(v.holds<Inner>());
    v.if_let<Inner>([](Inner& inner) {
        CHECK(inner.holds<bool>());
        inner.if_let<bool>([](bool& b) { CHECK(b == true); });
    });

    // BiggerWithNiche (32 bytes) is the larger alternative and has a real
    // niche (its own bool flag at offset 24); Inner (8 bytes) fits before
    // it, so Outer drops its discriminant entirely and reuses that same
    // niche field - one reserved sentinel for Inner, leaving Outer's own
    // niche as BiggerWithNiche's original [0, 1] extended by that one
    // consumed sentinel to [0, 2].
    CHECK(Outer::is_niche_optimized);
    CHECK(sizeof(Outer) == sizeof(BiggerWithNiche));
    CHECK(niches::Niche<Outer>::has_niche);
    CHECK(niches::Niche<Outer>::range.offset == offsetof(BiggerWithNiche, flag));
    CHECK(niches::Niche<Outer>::range.width == sizeof(bool));
    CHECK(niches::Niche<Outer>::range.valid_start == 0);
    CHECK(niches::Niche<Outer>::range.valid_end == 2);
}

TEST_CASE("Variant<Ts...> nests correctly even when the outer stays tagged, still gaining a niche "
          "from its own shrunk discriminant") {
    // Inner (8 bytes) ties NoNicheAtAll (8 bytes) for donor, so Inner wins
    // on the first-found rule; Inner does carry a niche (its own shrunk
    // discriminant, from the previous test group), but that niche's
    // 1-byte field leaves no room for an 8-byte sibling anywhere in an
    // 8-byte total storage, so VariantLayout correctly refuses to drop
    // the discriminant here. Outer stays tagged - but that discriminant
    // is itself shrunk and exposed as a niche, so nesting still isn't a
    // dead end even in the case that can't go further.
    using Inner = niches::Variant<bool, int>;
    using Outer = niches::Variant<Inner, NoNicheAtAll>;

    auto v = Outer(std::in_place_type<NoNicheAtAll>, NoNicheAtAll{1, 2});
    CHECK(v.holds<NoNicheAtAll>());
    v.if_let<NoNicheAtAll>([](NoNicheAtAll& n) {
        CHECK(n.x == 1);
        CHECK(n.y == 2);
    });

    CHECK_FALSE(Outer::is_niche_optimized);
    CHECK(niches::Niche<Outer>::has_niche);
    CHECK(niches::Niche<Outer>::range.offset == Outer::discriminant_offset());
    CHECK(niches::Niche<Outer>::range.valid_start == 0);
    CHECK(niches::Niche<Outer>::range.valid_end == 1);
}

TEST_CASE("Variant<Ts...> dispatches correctly across a donor plus three distinct non-donor "
          "alternatives") {
    // Same 4-way mix VariantLayout's own test already proved optimizable;
    // this exercises that decision actually being consumed by real
    // storage - each of the three non-donor alternatives gets its own
    // distinct reserved sentinel, and construct/get/holds/index must
    // dispatch every one of them correctly, not just the first.
    using V = niches::Variant<BiggerPayload1, BiggerPayload2, BiggerNoNiche, BiggerWithNiche>;
    CHECK(V::is_niche_optimized);
    CHECK(sizeof(V) == sizeof(BiggerWithNiche));

    auto v0 = V(std::in_place_type<BiggerPayload1>, BiggerPayload1{1, 2, 3});
    CHECK(v0.holds<BiggerPayload1>());
    v0.if_let<BiggerPayload1>([](BiggerPayload1& p) { CHECK(p.y == 2); });
    CHECK(v0.index() == 0);

    auto v1 = V(std::in_place_type<BiggerPayload2>, BiggerPayload2{{'a', 'b', 'c'}});
    CHECK(v1.holds<BiggerPayload2>());
    v1.if_let<BiggerPayload2>([](BiggerPayload2& p) { CHECK(p.c[1] == 'b'); });
    CHECK(v1.index() == 1);

    auto v2 = V(std::in_place_type<BiggerNoNiche>, BiggerNoNiche{9, 2.5});
    CHECK(v2.holds<BiggerNoNiche>());
    v2.if_let<BiggerNoNiche>([](BiggerNoNiche& n) { CHECK(n.b == doctest::Approx(2.5)); });
    CHECK(v2.index() == 2);

    auto v3 = V(std::in_place_type<BiggerWithNiche>, BiggerWithNiche{1, 2, 3, true});
    CHECK(v3.holds<BiggerWithNiche>());
    v3.if_let<BiggerWithNiche>([](BiggerWithNiche& w) { CHECK(w.flag == true); });
    CHECK(v3.index() == 3);
}

TEST_CASE("Variant<Ts...> move-assignment through niche-optimized storage destroys the old "
          "alternative, not the newly moved-in one") {
    // Direct regression test for a real bug caught while building this:
    // move-assignment originally routed the moved-from payload through
    // construct<T>(T value), whose by-value parameter is itself
    // move-constructed from the source and then destroyed when construct
    // returns - an extra, spurious destructor call on top of the one
    // legitimate destruction of the *old* alternative. Fixed by having
    // move-assignment placement-new directly from the source into the
    // destination, sharing only the tag-marking logic with construct<T>.
    using V = niches::Variant<BigWithNiche, TrackInt>;
    CHECK(V::is_niche_optimized);

    auto a = V(std::in_place_type<BigWithNiche>, BigWithNiche{1.0, 2.0, true});
    auto b = V(std::in_place_type<TrackInt>, TrackInt(7));
    TrackInt::int_destroyed = 0;

    a = std::move(b);
    CHECK(TrackInt::int_destroyed == 0);
    CHECK(a.holds<TrackInt>());
    a.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 7); });
}

TEST_CASE("Variant<T> with a single alternative reduces to exactly that alternative's own niche") {
    using V = niches::Variant<SoloAlt>;
    CHECK(V::is_niche_optimized);
    CHECK(sizeof(V) == sizeof(SoloAlt));

    auto v = V(std::in_place_type<SoloAlt>, SoloAlt{42, true});
    CHECK(v.holds<SoloAlt>());
    v.if_let<SoloAlt>([](SoloAlt& s) { CHECK(s.x == 42); });
    CHECK(v.index() == 0);

    CHECK(niches::Niche<V>::has_niche);
    CHECK(niches::Niche<V>::range.offset == offsetof(SoloAlt, flag));
    CHECK(niches::Niche<V>::range.valid_start == 0);
    CHECK(niches::Niche<V>::range.valid_end == 1);
}

TEST_CASE("Variant<T> with a single alternative that has NO niche of its own still drops its "
          "discriminant entirely - a single alternative is unconditionally active, so there's "
          "nothing to discriminate regardless of whether it has a niche") {
    // Regression test for a real bug: sizeof(Variant<int>) was 8 (a full
    // discriminant byte plus padding to align the 4-byte payload), not 4,
    // because niche_optimizable used to require the donor to have a
    // niche unconditionally - correct whenever there's more than one
    // alternative, but int has none and there was nothing else to fall
    // back on for the single-alternative case.
    using V = niches::Variant<int>;
    CHECK(V::is_niche_optimized);
    CHECK(sizeof(V) == sizeof(int));

    auto v = V(std::in_place_type<int>, 42);
    CHECK(v.holds<int>());
    CHECK(v.index() == 0);
    v.match([](int& i) { CHECK(i == 42); });
    v.if_let<int>([](int& i) { CHECK(i == 42); });

    auto moved = std::move(v);
    CHECK(moved.holds<int>());
    moved.if_let<int>([](int& i) { CHECK(i == 42); });

    // int itself has no niche, and there's no discriminant to shrink into
    // one either - Variant<int> correctly offers nothing to an outer
    // consumer.
    CHECK_FALSE(niches::Niche<V>::has_niche);
}

TEST_CASE("a struct containing a Variant<T> member where T has no niche of its own does not "
          "pick up a bogus derived niche") {
    struct HasSingleAltVariant : niches::DeriveNiche {
        niches::Variant<int> v;
        int payload;
    };
    CHECK_FALSE(niches::Niche<HasSingleAltVariant>::has_niche);
}

TEST_CASE("Variant<Ts...> const-qualified if_let<T>() returns the active alternative") {
    using V = niches::Variant<int, bool>;
    const V v = V(std::in_place_type<int>, 99);
    CHECK(v.holds<int>());
    v.if_let<int>([](const int& i) { CHECK(i == 99); });
}

TEST_CASE("Variant<Ts...> places a non-donor alternative after the niche field when nothing fits "
          "before it") {
    // NicheAtStart's niche sits at offset 0, so no sibling can ever fit
    // *before* it (that would need a negative size) - the only viable
    // placement is fits_around_niche's "after" branch, otherwise
    // untested by any other case in this file.
    using V = niches::Variant<NicheAtStart, AfterAlt>;
    CHECK(V::is_niche_optimized);

    auto v1 = V(std::in_place_type<AfterAlt>,
                AfterAlt{{'x', 'y', 'z', '1', '2', '3', '4', '5', '6', '7'}});
    CHECK(v1.holds<AfterAlt>());
    v1.if_let<AfterAlt>([](AfterAlt& a) {
        CHECK(a.c[3] == '1');
        CHECK(a.c[9] == '7');
    });

    auto v2 = V(std::in_place_type<NicheAtStart>, NicheAtStart{false, 3.25});
    CHECK(v2.holds<NicheAtStart>());
    v2.if_let<NicheAtStart>([](NicheAtStart& n) { CHECK(n.payload == doctest::Approx(3.25)); });
}

TEST_CASE("Variant<Ts...> reads and writes a multi-byte niche tag correctly") {
    // Every other niche-optimized test here happens to use a 1-byte
    // (bool-derived) donor niche - WithNonZero16's niche is 2 bytes wide
    // (NonZero<std::int16_t>), exercising read_bytes/write_bytes beyond a
    // single byte.
    using V = niches::Variant<WithNonZero16, SixByteAlt>;
    CHECK(V::is_niche_optimized);

    auto v1 = V(std::in_place_type<WithNonZero16>,
                WithNonZero16{niches::NonZero<std::int16_t>(5), {0, 0, 0, 0, 0, 0}});
    CHECK(v1.holds<WithNonZero16>());
    v1.if_let<WithNonZero16>([](WithNonZero16& w) { CHECK(w.nz.get() == 5); });

    auto v2 = V(std::in_place_type<SixByteAlt>, SixByteAlt{{'a', 'b', 'c', 'd', 'e', 'f'}});
    CHECK(v2.holds<SixByteAlt>());
    v2.if_let<SixByteAlt>([](SixByteAlt& s) { CHECK(s.c[5] == 'f'); });
    CHECK_FALSE(v2.holds<WithNonZero16>());
}

TEST_CASE("Variant<Ts...>'s own discriminant is shrunk to fit and exposed as a niche") {
    // index_ used to be a full std::size_t no matter how few alternatives
    // there were - a two-alternative Variant<bool, char> wasted almost all
    // of an 8-byte field's range and exposed no niche of its own. It's now
    // shrunk to the smallest type that can hold sizeof...(Ts) values, and
    // whatever spare patterns that leaves are exposed as a niche - the same
    // "shrink the tag, then still try to find a niche in it" rustc does for
    // ordinary tagged enums.
    using V = niches::Variant<bool, char>;
    CHECK(std::is_same_v<V::Discriminant, std::uint8_t>);
    CHECK(sizeof(V) == 2);
    CHECK(sizeof(std::size_t) == 8);

    CHECK(niches::Niche<V>::has_niche);
    CHECK(niches::Niche<V>::range.offset == V::discriminant_offset());
    CHECK(niches::Niche<V>::range.width == 1);
    CHECK(niches::Niche<V>::range.valid_start == 0);
    CHECK(niches::Niche<V>::range.valid_end == 1);
}

TEST_CASE("Variant<Ts...>'s discriminant widens to absorb alignment padding instead of leaving it "
          "as dead space, when the alternatives need it") {
    // Two same-size (4 bytes), no-niche, 4-byte-aligned alternatives: a
    // 1-byte discriminant (enough for 2 values) would leave the compiler
    // to insert 3 bytes of real, uncontrolled padding before the 4-byte
    // payload - dead space nobody can safely read meaning into. Widening
    // the discriminant to 4 bytes (matching storage_align) costs nothing
    // (those bytes were being spent either way), but turns them into a
    // real, library-controlled field with a known, narrow valid range -
    // exposable as a genuine niche.
    struct FourByteA {
        int x;
    };
    struct FourByteB {
        int y;
    };
    using V = niches::Variant<FourByteA, FourByteB>;
    CHECK_FALSE(V::is_niche_optimized);
    CHECK(std::is_same_v<V::Discriminant, std::uint32_t>);
    CHECK(sizeof(V) == 8); // unchanged from the narrow-tag scheme: 4 (tag) + 4 (payload)
    CHECK(alignof(V) == 4);

    CHECK(niches::Niche<V>::has_niche);
    CHECK(niches::Niche<V>::range.width == 4);
    CHECK(niches::available(niches::Niche<V>::range) == 4294967294ULL); // 2^32 - 2, not 254

    auto v = V(std::in_place_type<FourByteA>, FourByteA{7});
    CHECK(v.holds<FourByteA>());
    v.if_let<FourByteA>([](FourByteA& a) { CHECK(a.x == 7); });
    v = V(std::in_place_type<FourByteB>, FourByteB{9});
    CHECK(v.holds<FourByteB>());
    v.if_let<FourByteB>([](FourByteB& b) { CHECK(b.y == 9); });
}

TEST_CASE("Variant<Ts...>'s discriminant does not widen when storage_align is already as tight "
          "as the tag needs to be") {
    // Variant<bool, char> (storage_align == 1) is exactly the case the
    // previous test's TEST_CASE just above already covers - checked here
    // explicitly, alongside the new widening behavior, as a reminder that
    // max(1, 1) == 1 leaves this case correctly unaffected.
    using V = niches::Variant<bool, char>;
    CHECK(std::is_same_v<V::Discriminant, std::uint8_t>);
}

TEST_CASE("Variant<Ts...>'s discriminant caps at uint64_t when an alternative's alignment "
          "exceeds it - some residual padding may remain in this rare case, but it must still "
          "compile and function correctly") {
    struct alignas(16) Overaligned {
        char c[16];
    };
    struct AlsoOveraligned {
        alignas(16) char c[20];
    };
    using V = niches::Variant<Overaligned, AlsoOveraligned>;
    CHECK(std::is_same_v<V::Discriminant, std::uint64_t>);
    CHECK(alignof(V) == 16);

    auto v = V(std::in_place_type<Overaligned>, Overaligned{});
    CHECK(v.holds<Overaligned>());
    v = V(std::in_place_type<AlsoOveraligned>, AlsoOveraligned{});
    CHECK(v.holds<AlsoOveraligned>());
}

TEST_CASE("discriminant_width<Count, Align>() stays well-defined for Count > 65536 even on a "
          "target where std::size_t is only 32 bits wide") {
    // Real bug, found by actually cross-compiling to a genuine 32-bit
    // target (arm-none-eabi), not just reasoned about: the Count > 65536
    // branch used to compare against std::size_t{1} << 32 - well-defined
    // on this project's usual 64-bit host (size_t is 8 bytes, 32 < 64),
    // but shifting a 32-bit std::size_t by 32 is undefined behavior (the
    // shift amount must be strictly less than the operand's own width),
    // and GCC hard-errors on it once the branch actually gets evaluated
    // on such a target. Fixed by shifting within std::uint64_t (fixed at
    // 64 bits by <cstdint>'s own guarantee) instead of std::size_t.
    // These specific Count values are chosen to actually reach and
    // evaluate that branch - Count <= 65536 never touches it at all,
    // which is exactly why this went unnoticed until real cross-
    // compilation exercised it.
    static_assert(niches::discriminant_width<100000, 1>() == 4);
    static_assert(niches::discriminant_width<100000, 8>() == 8);
    CHECK(true);
}

TEST_CASE("Variant<Ts...>'s discriminant niche still holds() and destroys() correctly across all "
          "alternatives") {
    // Shrinking index_'s storage type must not change which alternative
    // move/destroy/holds/get dispatch to - regression check against the
    // discriminant type change itself, independent of the niche exposure.
    using V = niches::Variant<TrackBool, TrackInt>;
    {
        auto v = V(std::in_place_type<TrackInt>, TrackInt(7));
        TrackInt::int_destroyed = 0;
        TrackBool::bool_destroyed = 0;
        CHECK(v.holds<TrackInt>());
        v.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 7); });
    }
    CHECK(TrackInt::int_destroyed == 1);
    CHECK(TrackBool::bool_destroyed == 0);
}

TEST_CASE("is_alternative_v/all_distinct_v report correctly - checked directly, since there's no "
          "infrastructure here for compile-time 'must fail to compile' tests") {
    static_assert(niches::is_alternative_v<int, int, bool>);
    static_assert(!niches::is_alternative_v<double, int, bool>);
    static_assert(niches::all_distinct_v<int, bool, double>);
    static_assert(!niches::all_distinct_v<int, bool, int>);
    static_assert(niches::all_distinct_v<>);
    CHECK(true);
}

TEST_CASE("Variant<Ts...>'s std::in_place_type_t<T> constructor builds in place from "
          "arbitrary constructor arguments") {
    struct Point {
        int x, y;
        Point(int x_, int y_) : x(x_), y(y_) {
        }
    };
    using V = niches::Variant<Point, bool>;
    auto v = V(std::in_place_type<Point>, 3, 4);
    CHECK(v.holds<Point>());
    v.if_let<Point>([](Point& p) {
        CHECK(p.x == 3);
        CHECK(p.y == 4);
    });
}

TEST_CASE("Variant<Ts...>'s std::in_place_type_t<T> constructor supports a move-only "
          "alternative via forwarding, no copy") {
    struct MoveOnly {
        int value;
        explicit MoveOnly(int v) : value(v) {
        }
        MoveOnly(const MoveOnly&) = delete;
        MoveOnly(MoveOnly&&) = default;
    };
    using V = niches::Variant<MoveOnly, bool>;
    auto v = V(std::in_place_type<MoveOnly>, 7);
    v.if_let<MoveOnly>([](MoveOnly& m) { CHECK(m.value == 7); });
    auto moved = std::move(v);
    moved.if_let<MoveOnly>([](MoveOnly& m) { CHECK(m.value == 7); });
}

TEST_CASE("Variant<Ts...>'s std::in_place_type_t<T> constructor's noexcept honestly reflects "
          "only T's own construction - unlike the old create<T> static factory it replaced, it "
          "does NOT need to also account for Variant's own move constructor") {
    // The old create<T> static factory returned Variant by value, and
    // NRVO was never guaranteed by the standard - if the compiler didn't
    // elide it, Variant's own move constructor genuinely ran and could
    // throw if some OTHER Ts... had a throwing move, even when T itself
    // constructed without throwing - so its noexcept spec had to AND in
    // (is_nothrow_move_constructible_v<Ts> && ...) to stay honest.
    //
    // A real constructor has no such step: it builds T directly into
    // its own storage_ via construct<T>, never through a temporary
    // Variant that then gets move-constructed into place - so the
    // ThrowingMove case below is now noexcept (a genuine improvement,
    // not an oversight): its move ctor being throwing is simply
    // irrelevant to a call path that never invokes it.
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
    // T's own CONSTRUCTION (as opposed to its move) is what the
    // constructor's noexcept spec actually tracks - these two types
    // isolate that: same-shaped types, differing only in whether their
    // (single-int-argument) constructor itself is declared noexcept.
    struct ThrowingConstruct {
        explicit ThrowingConstruct(int) noexcept(false) {
        }
    };
    struct NothrowConstruct {
        explicit NothrowConstruct(int) noexcept {
        }
    };
    static_assert(!std::is_nothrow_move_constructible_v<niches::Variant<ThrowingMove, int>>);
    static_assert(std::is_nothrow_move_constructible_v<niches::Variant<NothrowMove, int>>);
    static_assert(noexcept(niches::Variant<ThrowingMove, int>(std::in_place_type<ThrowingMove>)));
    static_assert(noexcept(niches::Variant<NothrowMove, int>(std::in_place_type<NothrowMove>)));
    static_assert(!noexcept(
        niches::Variant<ThrowingConstruct, int>(std::in_place_type<ThrowingConstruct>, 1)));
    static_assert(
        noexcept(niches::Variant<NothrowConstruct, int>(std::in_place_type<NothrowConstruct>, 1)));
    CHECK(true);
}

TEST_CASE("Variant<Ts...>::emplace<T> rebuilds the same alternative in place, forwarding "
          "arbitrary constructor arguments") {
    struct Point {
        int x, y;
        Point(int x_, int y_) : x(x_), y(y_) {
        }
    };
    using V = niches::Variant<Point, bool>;
    auto v = V(std::in_place_type<Point>, 3, 4);
    auto& ref = v.emplace<Point>(5, 6);
    CHECK(v.holds<Point>());
    CHECK(ref.x == 5);
    CHECK(ref.y == 6);
    v.if_let<Point>([](Point& p) {
        CHECK(p.x == 5);
        CHECK(p.y == 6);
    });
}

TEST_CASE("Variant<Ts...>::emplace<T> switches to a different alternative, destroying the old "
          "value exactly once and never touching the new one") {
    using V = niches::Variant<TrackBool, TrackInt>;
    auto v = V(std::in_place_type<TrackBool>, TrackBool(true));
    TrackInt::int_destroyed = 0;
    TrackBool::bool_destroyed = 0;

    v.emplace<TrackInt>(TrackInt(42));
    CHECK(TrackBool::bool_destroyed == 1);
    // Exactly one, not zero: the call-site temporary TrackInt(42) is
    // itself destroyed once it's been moved into storage - only a
    // *second* destroy here would indicate the newly emplaced value
    // was wrongly destroyed too.
    CHECK(TrackInt::int_destroyed == 1);
    CHECK(v.holds<TrackInt>());
    v.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 42); });
}

TEST_CASE("Variant<Ts...>::emplace<T> works identically through niche-optimized storage, "
          "switching between the donor and a non-donor alternative") {
    using V = niches::Variant<BigWithNiche, SmallAlt>;
    static_assert(V::is_niche_optimized);
    auto v = V(std::in_place_type<BigWithNiche>, BigWithNiche{1.0, 2.0, true});
    v.emplace<SmallAlt>(SmallAlt{9});
    CHECK(v.holds<SmallAlt>());
    v.if_let<SmallAlt>([](SmallAlt& s) { CHECK(s.x == 9); });

    v.emplace<BigWithNiche>(BigWithNiche{3.0, 4.0, false});
    CHECK(v.holds<BigWithNiche>());
    v.if_let<BigWithNiche>([](BigWithNiche& b) {
        CHECK(b.a == doctest::Approx(3.0));
        CHECK(b.flag == false);
    });
}

TEST_CASE("Variant<Ts...>::emplace<T> on a reference alternative rebinds to the new referent, "
          "without touching the old one") {
    using V = niches::Variant<int&, bool>;
    int a = 1;
    int b = 2;
    auto v = V(std::in_place_type<int&>, a);
    auto& ref = v.emplace<int&>(b);
    CHECK(&ref == &b);
    v.if_let<int&>([&](int& r) { CHECK(&r == &b); });
    CHECK(a == 1); // untouched - emplace never wrote through the old referent
}

TEST_CASE("Variant<Ts...>::emplace<T> stays exception-safe when T's constructor throws, "
          "leaving the Variant valueless rather than pointing at the just-destroyed old value") {
    struct Thrower {
        int* ptr = nullptr;
        explicit Thrower(bool should_throw) {
            if (should_throw) {
                throw std::runtime_error("boom");
            }
            ptr = new int[4];
        }
        Thrower(Thrower&& other) noexcept(false) : ptr(other.ptr) {
            other.ptr = nullptr;
        }
        ~Thrower() {
            delete[] ptr;
        }
    };
    using V = niches::Variant<bool, Thrower>;
    static_assert(V::Layout::needs_valueless);

    auto v = V(std::in_place_type<bool>, true);
    CHECK_THROWS_AS(v.emplace<Thrower>(true), std::runtime_error);
    CHECK(v.valueless_by_exception());
    CHECK(v.index() == niches::variant_npos);

    // Still usable afterward.
    v.emplace<bool>(false);
    CHECK(!v.valueless_by_exception());
    CHECK(v.holds<bool>());
}

TEST_CASE("Variant<Ts...> holds a T& alternative, preserving referent identity through get() and "
          "move") {
    using V = niches::Variant<int&, double>;
    int x = 99;
    auto v = V(std::in_place_type<int&>, x);
    CHECK(v.holds<int&>());
    v.if_let<int&>([&](int& r) { CHECK(&r == &x); });

    v.if_let<int&>([](int& r) { r = 100; });
    CHECK(x == 100); // confirms it's a genuine reference, not a copy

    auto moved = std::move(v);
    moved.if_let<int&>([&](int& r) { CHECK(&r == &x); });

    const auto& cmoved = moved;
    cmoved.if_let<int&>([&](const int& r) { CHECK(&r == &x); });
}

TEST_CASE("Variant<Ts...> holds a T&& alternative via the safe pattern (bind to a named local, "
          "then pass that)") {
    using V = niches::Variant<int&&, double>;
    int y = 5;
    auto v = V(std::in_place_type<int&&>, std::move(y));
    CHECK(v.holds<int&&>());
    v.if_let<int&&>([&](int& r) { CHECK(&r == &y); });
}

TEST_CASE("Variant<Ts...> destroying a reference alternative is a correct no-op - the referent "
          "is untouched") {
    using V = niches::Variant<int&, bool>;
    int w = 1;
    {
        auto v = V(std::in_place_type<int&>, w);
        (void)v;
    } // v destroyed here - must not touch w at all
    CHECK(w == 1);
}

TEST_CASE("Variant<Ts...> places a reference alternative as a non-donor sibling around a real "
          "donor niche, with zero storage overhead") {
    // BigWithNiche (24 bytes, niche at offset 16 via reflection-derived
    // struct niche) is unambiguously the largest, so it's the donor;
    // int& (stored as an 8-byte pointer via StorageRepresentation) fits
    // entirely before the niche field.
    using V = niches::Variant<BigWithNiche, int&>;
    static_assert(!std::is_reference_v<V::Layout::Donor>);
    CHECK(V::is_niche_optimized);
    CHECK(sizeof(V) == sizeof(BigWithNiche));

    int z = 3;
    auto v = V(std::in_place_type<int&>, z);
    CHECK(v.holds<int&>());
    v.if_let<int&>([&](int& r) { CHECK(&r == &z); });

    auto v2 = V(std::in_place_type<BigWithNiche>, BigWithNiche{1.0, 2.0, true});
    CHECK(v2.holds<BigWithNiche>());
    v2.if_let<BigWithNiche>([](BigWithNiche& b) { CHECK(b.flag == true); });
}

TEST_CASE("Variant<Ts...> move_construct_at/move-assignment through the new Args...-forwarding "
          "construct<T> introduces no extra destructor calls") {
    // Regression test for the mark_active/construct simplification: since
    // construct<T> now takes Args... (forwarding references) instead of a
    // single by-value T, routing move_construct_at through it directly
    // must not reintroduce the spurious extra move+destroy bug a by-value
    // parameter caused previously.
    using V = niches::Variant<TrackInt, TrackBool>;
    {
        auto a = V(std::in_place_type<TrackInt>, 1);
        auto b = V(std::in_place_type<TrackBool>, true);
        TrackInt::int_destroyed = 0;
        TrackBool::bool_destroyed = 0;

        auto c = std::move(a);
        CHECK(TrackInt::int_destroyed == 0);
        c.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 1); });

        // Reset again right before the assignment under test, after d's
        // own construction: TrackBool's constructor isn't marked
        // noexcept, so construct<T> can't prove it's nothrow and builds
        // it on the stack first before moving it into place (exactly
        // mirroring std::variant's own documented behavior for a type
        // whose nothrow-ness can't be proven) - a real, one-time extra
        // move+destroy of that temporary, unrelated to the
        // move-assignment this test is actually about.
        auto d = V(std::in_place_type<TrackBool>, false);
        TrackBool::bool_destroyed = 0;
        d = std::move(c);
        CHECK(TrackInt::int_destroyed == 0);
        CHECK(TrackBool::bool_destroyed == 1); // d's old TrackBool(false), destroyed exactly once
        d.if_let<TrackInt>([](TrackInt& t) { CHECK(t.value == 1); });
    }
}

TEST_CASE("Variant<Ts...>::if_let<T>() on the wrong alternative silently does nothing instead of "
          "triggering UB - the closure-based replacement for the removed assert-then-UB get<T>()") {
    using V = niches::Variant<int, bool>;
    auto v = V(std::in_place_type<int>, 42);
    CHECK(v.holds<int>());

    bool wrong_fired = false;
    v.if_let<bool>([&](bool&) { wrong_fired = true; });
    CHECK_FALSE(wrong_fired);

    bool right_fired = false;
    v.if_let<int>([&](int& i) {
        right_fired = true;
        CHECK(i == 42);
    });
    CHECK(right_fired);

    // if_let's then/else form makes the "wrong alternative" outcome
    // explicit rather than silent, when that's what's wanted.
    auto else_result = v.if_let<bool>([](bool&) { return 1; }, [] { return -1; });
    CHECK(else_result == -1);

    const V& cv = v;
    bool const_wrong_fired = false;
    cv.if_let<bool>([&](const bool&) { const_wrong_fired = true; });
    CHECK_FALSE(const_wrong_fired);
}

TEST_CASE("Variant<Ts...>::match() dispatches via overload-set resolution: a typed closure wins "
          "over a generic catch-all when both are present") {
    using V = niches::Variant<Custom, int>;

    auto v1 = V(std::in_place_type<Custom>, Custom{7, 3.14});
    auto r1 = v1.match([](Custom& c) { return c.a; }, [](auto&) { return -1; });
    CHECK(r1 == 7);

    // the catch-all handles int here, and can freely mutate through it -
    // match()'s deducing-this dispatch only ever instantiates a closure
    // against the one Self the actual call site has, so there's no need to
    // guard against also being instantiated with a const-qualified
    // argument (see match()'s own doc comment for the &/const&/&& overload
    // trio this replaced, which did have that problem).
    auto v2 = V(std::in_place_type<int>, 9);
    auto r2 = v2.match([](Custom&) { return -1; }, [](auto& x) { return int(x *= 10); });
    CHECK(r2 == 90);
    CHECK(v2.match([](Custom&) { return -1; }, [](int& x) { return x; }) == 90);
}

TEST_CASE("Variant<Ts...>::match() and if_let<T>()'s then/else form accept a mutating generic "
          "closure on a mutable Variant - confirming the &/const& sharp edge documented on "
          "match() is actually fixed, not just worked around") {
    using V = niches::Variant<Custom, int>;
    auto v = V(std::in_place_type<int>, 9);

    auto r1 = v.match([](Custom&) { return -1; },
                      [](auto& x) {
                          x += 1;
                          return x;
                      });
    CHECK(r1 == 10);
    CHECK(v.if_let<int>([](int& x) { return x; }, [] { return -1; }) == 10);

    auto r2 = v.if_let<int>(
        [](auto& x) {
            x += 1;
            return x;
        },
        [] { return -1; });
    CHECK(r2 == 11);
    CHECK(v.if_let<int>([](int& x) { return x; }, [] { return -1; }) == 11);
}

TEST_CASE("Variant<Ts...>::match() correctly dispatches to a reference-typed alternative") {
    using V = niches::Variant<int&, Custom>;
    int counter = 10;
    auto v = V(std::in_place_type<int&>, counter);

    auto r = v.match([](int& i) { return i; }, [](Custom&) { return -1; });
    CHECK(r == 10);

    v.match([](int& i) { i = 41; }, [](Custom&) {});
    CHECK(counter == 41);

    const V& cv = v;
    auto cr = cv.match([](const int& i) { return i; }, [](const Custom&) { return -1; });
    CHECK(cr == 41);
}

TEST_CASE("Variant<Ts...>::match() && moves a plain value alternative out of storage, both via "
          "std::move(v) and a temporary") {
    struct MoveTracker {
        int id;
        bool moved_from = false;
        explicit MoveTracker(int id_) : id(id_) {
        }
        MoveTracker(const MoveTracker&) = default;
        MoveTracker(MoveTracker&& other) noexcept : id(other.id) {
            other.moved_from = true;
        }
    };
    using V = niches::Variant<MoveTracker, Custom>;

    auto v = V(std::in_place_type<MoveTracker>, 42);
    auto id = std::move(v).match(
        [](MoveTracker&& mt) {
            MoveTracker taken = std::move(mt);
            return taken.id;
        },
        [](Custom&&) { return -1; });
    CHECK(id == 42);
    v.match([](MoveTracker& mt) { CHECK(mt.moved_from); }, [](Custom&) {});

    auto id2 = V(std::in_place_type<MoveTracker>, 7)
                   .match([](MoveTracker&& mt) { return mt.id; }, [](Custom&&) { return -1; });
    CHECK(id2 == 7);
}

TEST_CASE("Variant<Ts...>::match() && leaves a reference-typed alternative as the same lvalue "
          "the &/const& overloads use - there's no ownership to move for a referent the Variant "
          "never owned") {
    using V = niches::Variant<int&, double>;
    int x = 99;
    auto v = V(std::in_place_type<int&>, x);
    auto r =
        std::move(v).match([&](int& r) { return &r == &x ? 1 : 0; }, [](double&&) { return -1; });
    CHECK(r == 1);
}

TEST_CASE("Variant<Ts...>::if_let<T>() && moves a plain value alternative, with and without an "
          "else branch") {
    struct MoveTracker {
        int id;
        explicit MoveTracker(int id_) : id(id_) {
        }
        MoveTracker(const MoveTracker&) = default;
        MoveTracker(MoveTracker&&) = default;
    };
    using V = niches::Variant<MoveTracker, bool>;

    auto v1 = V(std::in_place_type<MoveTracker>, 55);
    int taken = -1;
    std::move(v1).if_let<MoveTracker>([&](MoveTracker&& mt) { taken = mt.id; });
    CHECK(taken == 55);

    auto v2 = V(std::in_place_type<bool>, true);
    auto r = std::move(v2).if_let<MoveTracker>([](MoveTracker&& mt) { return mt.id; },
                                               [] { return -1; });
    CHECK(r == -1);
}

// The tests below drive one Variant instance through many mutations in a
// row - repeated move-assignment cycling across every alternative, and
// in-place mutation of whichever alternative is currently active - across
// several distinct niche-optimized Variant<Ts...> shapes (donor field
// position varying from offset 0 to mid-struct, a multi-byte niche tag,
// and a 4-way alternative mix). Each round uses a value that changes from
// the round before, specifically so a bug that failed to actually update
// storage (leftover bytes from a prior round or a prior alternative
// leaking through) would show up as a wrong value, not just an
// accidentally-correct-looking one.

TEST_CASE("Variant<Ts...> survives repeated move-assignment cycles between a donor and a "
          "non-donor alternative without stale bytes leaking between them") {
    using V = niches::Variant<BigWithNiche, TrackInt>;
    CHECK(V::is_niche_optimized);

    auto v = V(std::in_place_type<BigWithNiche>, BigWithNiche{1.0, 2.0, true});
    for (int round = 0; round < 4; ++round) {
        v = V(std::in_place_type<TrackInt>, TrackInt(100 + round));
        CHECK(v.holds<TrackInt>());
        CHECK(v.index() == 1);
        v.if_let<TrackInt>([&](TrackInt& t) { CHECK(t.value == 100 + round); });

        v = V(std::in_place_type<BigWithNiche>,
              BigWithNiche{3.0 + round, 4.0 + round, round % 2 == 0});
        CHECK(v.holds<BigWithNiche>());
        CHECK(v.index() == 0);
        v.if_let<BigWithNiche>([&](BigWithNiche& b) {
            CHECK(b.a == doctest::Approx(3.0 + round));
            CHECK(b.b == doctest::Approx(4.0 + round));
            CHECK(b.flag == (round % 2 == 0));
        });
    }
}

TEST_CASE("Variant<Ts...> in-place mutation of the active alternative via if_let()/match() never "
          "disturbs the discriminant or bleeds into an inactive alternative's storage") {
    using V = niches::Variant<BigWithNiche, TrackInt>;

    // Mutating the DONOR's own niche-donating field (BigWithNiche.flag)
    // between its two legitimate values must never be confused with one
    // of the reserved sentinel patterns beyond [0, 1].
    auto v = V(std::in_place_type<BigWithNiche>, BigWithNiche{5.0, 6.0, true});
    for (int i = 0; i < 5; ++i) {
        bool next = (i % 2 == 0);
        v.if_let<BigWithNiche>([&](BigWithNiche& b) { b.flag = next; });
        CHECK(v.holds<BigWithNiche>());
        CHECK(v.index() == 0);
        v.if_let<BigWithNiche>([&](BigWithNiche& b) {
            CHECK(b.flag == next);
            CHECK(b.a == doctest::Approx(5.0));
            CHECK(b.b == doctest::Approx(6.0));
        });
    }

    // Mutating a NON-donor alternative's payload to extreme values must
    // not bleed into the (adjacent-in-storage) niche tag bytes.
    auto v2 = V(std::in_place_type<TrackInt>, TrackInt(1));
    for (int i = 0; i < 5; ++i) {
        int next = (i % 2 == 0) ? -1 : 0x7fffffff;
        v2.match([](BigWithNiche&) {}, [&](TrackInt& t) { t.value = next; });
        CHECK(v2.holds<TrackInt>());
        CHECK(v2.index() == 1);
        v2.if_let<TrackInt>([&](TrackInt& t) { CHECK(t.value == next); });
    }
}

TEST_CASE("Variant<Ts...> mutation cycling is correct when the donor's niche sits at offset 0 - "
          "nothing can fit before it, so only fits_around_niche's 'place after' branch is ever "
          "exercised for the sibling") {
    using V = niches::Variant<NicheAtStart, AfterAlt>;
    CHECK(V::is_niche_optimized);

    auto v = V(std::in_place_type<NicheAtStart>, NicheAtStart{true, 1.5});
    for (int round = 0; round < 4; ++round) {
        v = V(std::in_place_type<AfterAlt>, AfterAlt{{static_cast<char>('a' + round), 'b', 'c', 'd',
                                                      'e', 'f', 'g', 'h', 'i', 'j'}});
        CHECK(v.holds<AfterAlt>());
        v.if_let<AfterAlt>([&](AfterAlt& a) { CHECK(a.c[0] == static_cast<char>('a' + round)); });

        v = V(std::in_place_type<NicheAtStart>, NicheAtStart{round % 2 == 0, 2.5 + round});
        CHECK(v.holds<NicheAtStart>());
        v.if_let<NicheAtStart>([&](NicheAtStart& n) {
            CHECK(n.flag == (round % 2 == 0));
            CHECK(n.payload == doctest::Approx(2.5 + round));
        });
    }
}

TEST_CASE("Variant<Ts...> mutation cycling is correct with a multi-byte (2-byte) niche tag "
          "field, including in-place mutation of the tag field itself across several valid "
          "values") {
    // Values deliberately span both bytes of the 2-byte tag (anything
    // above 255 needs the upper byte) - a value confined to the lower
    // byte alone would still round-trip "correctly" even if a bug
    // silently truncated every tag write to 1 byte, as long as the
    // upper byte happened to already be zero from a previous round;
    // confirmed by literally injecting that exact bug during development
    // and finding this test needed exactly this fix to catch it.
    using V = niches::Variant<WithNonZero16, SixByteAlt>;
    CHECK(V::is_niche_optimized);

    auto v = V(std::in_place_type<WithNonZero16>,
               WithNonZero16{niches::NonZero<std::int16_t>(1000), {0, 0, 0, 0, 0, 0}});
    for (int round = 0; round < 4; ++round) {
        // SixByteAlt's sentinel is 0x0000 (the donor niche's own spare
        // value wraps to 0) - switching to it right after a donor value
        // with a non-zero upper byte means a truncated sentinel write
        // would leave that stale non-zero upper byte behind, and
        // holds<SixByteAlt>() below would correctly see the wrong tag.
        v = V(std::in_place_type<SixByteAlt>,
              SixByteAlt{{static_cast<char>('A' + round), 'B', 'C', 'D', 'E', 'F'}});
        CHECK(v.holds<SixByteAlt>());
        v.if_let<SixByteAlt>(
            [&](SixByteAlt& s) { CHECK(s.c[0] == static_cast<char>('A' + round)); });

        auto next_nz = static_cast<std::int16_t>(1000 + round * 500);
        v = V(std::in_place_type<WithNonZero16>,
              WithNonZero16{niches::NonZero<std::int16_t>(next_nz), {0, 0, 0, 0, 0, 0}});
        CHECK(v.holds<WithNonZero16>());
        v.if_let<WithNonZero16>([&](WithNonZero16& w) { CHECK(w.nz.get() == next_nz); });
    }

    for (std::int16_t val :
         {int16_t{300}, int16_t{1500}, int16_t{4000}, int16_t{7}, int16_t{9000}}) {
        v.if_let<WithNonZero16>(
            [&](WithNonZero16& w) { w.nz = niches::NonZero<std::int16_t>(val); });
        CHECK(v.holds<WithNonZero16>());
        v.if_let<WithNonZero16>([&](WithNonZero16& w) { CHECK(w.nz.get() == val); });
    }
}

TEST_CASE("Variant<Ts...> mutation cycling correctly dispatches across four distinct "
          "alternatives sharing one donor niche, over multiple rounds") {
    using V = niches::Variant<BiggerPayload1, BiggerPayload2, BiggerNoNiche, BiggerWithNiche>;
    CHECK(V::is_niche_optimized);

    auto v = V(std::in_place_type<BiggerWithNiche>, BiggerWithNiche{1, 2, 3, true});
    for (int round = 0; round < 3; ++round) {
        v = V(std::in_place_type<BiggerPayload1>, BiggerPayload1{round, round + 1, round + 2});
        CHECK(v.holds<BiggerPayload1>());
        CHECK(v.index() == 0);
        v.if_let<BiggerPayload1>([&](BiggerPayload1& p) { CHECK(p.y == round + 1); });

        v = V(std::in_place_type<BiggerPayload2>,
              BiggerPayload2{{static_cast<char>('a' + round), 'x', 'y'}});
        CHECK(v.holds<BiggerPayload2>());
        CHECK(v.index() == 1);
        v.if_let<BiggerPayload2>(
            [&](BiggerPayload2& p) { CHECK(p.c[0] == static_cast<char>('a' + round)); });

        v = V(std::in_place_type<BiggerNoNiche>, BiggerNoNiche{round, 1.5 + round});
        CHECK(v.holds<BiggerNoNiche>());
        CHECK(v.index() == 2);
        v.if_let<BiggerNoNiche>(
            [&](BiggerNoNiche& n) { CHECK(n.b == doctest::Approx(1.5 + round)); });

        v = V(std::in_place_type<BiggerWithNiche>,
              BiggerWithNiche{double(round), round + 1.0, round + 2.0, round % 2 == 0});
        CHECK(v.holds<BiggerWithNiche>());
        CHECK(v.index() == 3);
        v.if_let<BiggerWithNiche>([&](BiggerWithNiche& b) { CHECK(b.flag == (round % 2 == 0)); });
    }
}

// match()/active_index() dispatch via a genuine switch statement -
// confirmed via -O2 disassembly to let the compiler pick jump-
// table/bit-test/comparison-tree lowering on its own, rather than an
// always-linear if-chain - chunked in slices of dispatch_switch_chunk
// alternatives (mirroring mpark/variant's own chunking) so there's no
// hard cap on alternative count: a value that misses every case in one
// chunk's switch falls through to the next chunk's switch instead of
// degrading to a linear scan. These tests exercise both a single-chunk
// (8-way) and a genuinely multi-chunk (70-way, spanning three chunks)
// Variant.
TEST_CASE("Variant<Ts...>::match() correctly dispatches every alternative of a genuinely "
          "divergent-shape 8-way niche-optimized Variant (the switch-based dispatch path)") {
    struct A {
        double x;
        bool valid;
    };
    struct B {
        char name[8];
    };
    struct C {
        long long counter;
    };
    struct D {
        float ratio;
        int tag;
    };
    struct E {
        unsigned char bytes[3];
    };
    struct F {
        short pair[2];
    };
    struct G {
        int a, b;
    };
    struct H {
        bool flags[4];
    };
    using V = niches::Variant<A, B, C, D, E, F, G, H>;
    CHECK(V::is_niche_optimized);

    auto dispatch = [](V& v) {
        return v.match([](A&) { return 0; }, [](B&) { return 1; }, [](C&) { return 2; },
                       [](D&) { return 3; }, [](E&) { return 4; }, [](F&) { return 5; },
                       [](G&) { return 6; }, [](H&) { return 7; });
    };

    auto va = V(std::in_place_type<A>, A{1.0, true});
    CHECK(va.index() == 0);
    CHECK(dispatch(va) == 0);
    auto vb = V(std::in_place_type<B>, B{"x"});
    CHECK(vb.index() == 1);
    CHECK(dispatch(vb) == 1);
    auto vc = V(std::in_place_type<C>, C{42});
    CHECK(vc.index() == 2);
    CHECK(dispatch(vc) == 2);
    auto vd = V(std::in_place_type<D>, D{1.5f, 7});
    CHECK(vd.index() == 3);
    CHECK(dispatch(vd) == 3);
    auto ve = V(std::in_place_type<E>, E{{1, 2, 3}});
    CHECK(ve.index() == 4);
    CHECK(dispatch(ve) == 4);
    auto vf = V(std::in_place_type<F>, F{{5, 6}});
    CHECK(vf.index() == 5);
    CHECK(dispatch(vf) == 5);
    auto vg = V(std::in_place_type<G>, G{9, 10});
    CHECK(vg.index() == 6);
    CHECK(dispatch(vg) == 6);
    auto vh = V(std::in_place_type<H>, H{{true, false, true, false}});
    CHECK(vh.index() == 7);
    CHECK(dispatch(vh) == 7);
}

namespace beyond_one_chunk {
    // The donor must be the *largest* alternative (donor_index() picks by
    // sizeof, first on a tie) and must actually have a niche - so the
    // real, data-carrying type goes first and ties on sizeof with every
    // other (empty) marker, winning the tie by pack order. An empty
    // marker's effective_payload_size is 0, so it trivially fits
    // "before" the donor's own niche field regardless of that niche's
    // width - unlike a same-sized type that actually carries data (e.g.
    // another bool-holding struct), which would have nowhere left to
    // store its own value once the donor's niche fully occupies the
    // shared storage.
    struct RealBool {
        bool v;
    };
    template <int N> struct Marker {};
} // namespace beyond_one_chunk

// 70 alternatives - spanning three dispatch_switch_chunk-wide slices
// (0-31, 32-63, 64-68) - to exercise match_dispatch_switch/
// rank_to_index_switch actually falling through from one chunk's switch
// to the next, not just a single chunk's worth of cases.
TEST_CASE("Variant<Ts...>::match()/index() correctly dispatch across multiple "
          "dispatch_switch_chunk-wide slices for a 70-alternative Variant") {
    using namespace beyond_one_chunk;
    using V = niches::Variant<
        RealBool, Marker<0>, Marker<1>, Marker<2>, Marker<3>, Marker<4>, Marker<5>, Marker<6>,
        Marker<7>, Marker<8>, Marker<9>, Marker<10>, Marker<11>, Marker<12>, Marker<13>, Marker<14>,
        Marker<15>, Marker<16>, Marker<17>, Marker<18>, Marker<19>, Marker<20>, Marker<21>,
        Marker<22>, Marker<23>, Marker<24>, Marker<25>, Marker<26>, Marker<27>, Marker<28>,
        Marker<29>, Marker<30>, Marker<31>, Marker<32>, Marker<33>, Marker<34>, Marker<35>,
        Marker<36>, Marker<37>, Marker<38>, Marker<39>, Marker<40>, Marker<41>, Marker<42>,
        Marker<43>, Marker<44>, Marker<45>, Marker<46>, Marker<47>, Marker<48>, Marker<49>,
        Marker<50>, Marker<51>, Marker<52>, Marker<53>, Marker<54>, Marker<55>, Marker<56>,
        Marker<57>, Marker<58>, Marker<59>, Marker<60>, Marker<61>, Marker<62>, Marker<63>,
        Marker<64>, Marker<65>, Marker<66>, Marker<67>, Marker<68>>;
    CHECK(V::is_niche_optimized);

    auto v0 = V(std::in_place_type<RealBool>, RealBool{true});
    CHECK(v0.index() == 0);
    CHECK(v0.holds<RealBool>());
    v0.if_let<RealBool>([](RealBool& b) { CHECK(b.v); });

    auto vm0 = V(std::in_place_type<Marker<0>>, Marker<0>{});
    CHECK(vm0.index() == 1);
    CHECK(vm0.holds<Marker<0>>());
    auto vm1 = V(std::in_place_type<Marker<1>>, Marker<1>{});
    CHECK(vm1.index() == 2);
    CHECK(vm1.holds<Marker<1>>());
    auto vm30 = V(std::in_place_type<Marker<30>>, Marker<30>{});
    CHECK(vm30.index() == 31);
    CHECK(vm30.holds<Marker<30>>());
    auto vm31 = V(std::in_place_type<Marker<31>>, Marker<31>{});
    CHECK(vm31.index() == 32);
    CHECK(vm31.holds<Marker<31>>());
    auto vm32 = V(std::in_place_type<Marker<32>>, Marker<32>{});
    CHECK(vm32.index() == 33);
    CHECK(vm32.holds<Marker<32>>());
    auto vm33 = V(std::in_place_type<Marker<33>>, Marker<33>{});
    CHECK(vm33.index() == 34);
    CHECK(vm33.holds<Marker<33>>());
    auto vm62 = V(std::in_place_type<Marker<62>>, Marker<62>{});
    CHECK(vm62.index() == 63);
    CHECK(vm62.holds<Marker<62>>());
    auto vm63 = V(std::in_place_type<Marker<63>>, Marker<63>{});
    CHECK(vm63.index() == 64);
    CHECK(vm63.holds<Marker<63>>());
    auto vm64 = V(std::in_place_type<Marker<64>>, Marker<64>{});
    CHECK(vm64.index() == 65);
    CHECK(vm64.holds<Marker<64>>());
    auto vm68 = V(std::in_place_type<Marker<68>>, Marker<68>{});
    CHECK(vm68.index() == 69);
    CHECK(vm68.holds<Marker<68>>());

    auto vlast = V(std::in_place_type<Marker<68>>, Marker<68>{});
    int last = vlast.match(
        [](RealBool&) { return -1; }, [](Marker<0>&) { return 0; }, [](Marker<1>&) { return 1; },
        [](Marker<2>&) { return 2; }, [](Marker<3>&) { return 3; }, [](Marker<4>&) { return 4; },
        [](Marker<5>&) { return 5; }, [](Marker<6>&) { return 6; }, [](Marker<7>&) { return 7; },
        [](Marker<8>&) { return 8; }, [](Marker<9>&) { return 9; }, [](Marker<10>&) { return 10; },
        [](Marker<11>&) { return 11; }, [](Marker<12>&) { return 12; },
        [](Marker<13>&) { return 13; }, [](Marker<14>&) { return 14; },
        [](Marker<15>&) { return 15; }, [](Marker<16>&) { return 16; },
        [](Marker<17>&) { return 17; }, [](Marker<18>&) { return 18; },
        [](Marker<19>&) { return 19; }, [](Marker<20>&) { return 20; },
        [](Marker<21>&) { return 21; }, [](Marker<22>&) { return 22; },
        [](Marker<23>&) { return 23; }, [](Marker<24>&) { return 24; },
        [](Marker<25>&) { return 25; }, [](Marker<26>&) { return 26; },
        [](Marker<27>&) { return 27; }, [](Marker<28>&) { return 28; },
        [](Marker<29>&) { return 29; }, [](Marker<30>&) { return 30; },
        [](Marker<31>&) { return 31; }, [](Marker<32>&) { return 32; },
        [](Marker<33>&) { return 33; }, [](Marker<34>&) { return 34; },
        [](Marker<35>&) { return 35; }, [](Marker<36>&) { return 36; },
        [](Marker<37>&) { return 37; }, [](Marker<38>&) { return 38; },
        [](Marker<39>&) { return 39; }, [](Marker<40>&) { return 40; },
        [](Marker<41>&) { return 41; }, [](Marker<42>&) { return 42; },
        [](Marker<43>&) { return 43; }, [](Marker<44>&) { return 44; },
        [](Marker<45>&) { return 45; }, [](Marker<46>&) { return 46; },
        [](Marker<47>&) { return 47; }, [](Marker<48>&) { return 48; },
        [](Marker<49>&) { return 49; }, [](Marker<50>&) { return 50; },
        [](Marker<51>&) { return 51; }, [](Marker<52>&) { return 52; },
        [](Marker<53>&) { return 53; }, [](Marker<54>&) { return 54; },
        [](Marker<55>&) { return 55; }, [](Marker<56>&) { return 56; },
        [](Marker<57>&) { return 57; }, [](Marker<58>&) { return 58; },
        [](Marker<59>&) { return 59; }, [](Marker<60>&) { return 60; },
        [](Marker<61>&) { return 61; }, [](Marker<62>&) { return 62; },
        [](Marker<63>&) { return 63; }, [](Marker<64>&) { return 64; },
        [](Marker<65>&) { return 65; }, [](Marker<66>&) { return 66; },
        [](Marker<67>&) { return 67; }, [](Marker<68>&) { return 68; });
    CHECK(last == 68);

    // move_construct_at/destroy_at are chunked the same way - exercise
    // both the move constructor and move-assignment operator (which
    // route through move_construct_at) across chunk-spanning source
    // indices, not just construction/index() as above.
    auto moved_from_chunk0 = V(std::in_place_type<Marker<5>>, Marker<5>{});
    auto moved0 = std::move(moved_from_chunk0);
    CHECK(moved0.index() == 6);
    CHECK(moved0.holds<Marker<5>>());

    auto moved_from_chunk1 = V(std::in_place_type<Marker<40>>, Marker<40>{});
    auto moved1 = std::move(moved_from_chunk1);
    CHECK(moved1.index() == 41);
    CHECK(moved1.holds<Marker<40>>());

    auto moved_from_chunk2 = V(std::in_place_type<Marker<66>>, Marker<66>{});
    auto moved2 = std::move(moved_from_chunk2);
    CHECK(moved2.index() == 67);
    CHECK(moved2.holds<Marker<66>>());

    auto assigned = V(std::in_place_type<RealBool>, RealBool{false});
    assigned = std::move(moved2);
    CHECK(assigned.index() == 67);
    CHECK(assigned.holds<Marker<66>>());
}

// needs_valueless_v<Ts...> - and hence Layout::needs_valueless - should
// be true exactly when some alternative's move (or, if the pack is
// copyable at all, copy) construction might throw, and false when every
// alternative is provably safe - the exact boundary the exception-safety
// mechanism below is built around.
TEST_CASE("Variant<Ts...>::Layout::needs_valueless reflects whether any alternative's move or "
          "copy construction could throw") {
    struct NothrowType {
        int v;
        explicit NothrowType(int v) noexcept : v(v) {
        }
    };
    struct ThrowingMoveType {
        int v;
        explicit ThrowingMoveType(int v) : v(v) {
        }
        ThrowingMoveType(ThrowingMoveType&&) noexcept(false) = default;
    };
    static_assert(!niches::needs_valueless_v<NothrowType, bool>);
    static_assert(niches::needs_valueless_v<ThrowingMoveType, bool>);
    static_assert(!niches::Variant<NothrowType, bool>::Layout::needs_valueless);
    static_assert(niches::Variant<ThrowingMoveType, bool>::Layout::needs_valueless);
    // A plain aggregate/hand-written constructor with no noexcept
    // annotation at all is still classified as "doesn't need valueless"
    // as long as its move constructor is - the common case this
    // library's own construct<T> already builds a temporary for instead
    // of needing the full valueless machinery (see the next test).
    struct UnannotatedCtor {
        int v;
        explicit UnannotatedCtor(int v) : v(v) {
        }
    };
    static_assert(!niches::needs_valueless_v<UnannotatedCtor, bool>);
    CHECK(true);
}

// The original bug this whole mechanism exists to close, confirmed
// separately under AddressSanitizer during development: construct<T>
// used to mark an alternative active *before* actually constructing it,
// so a throw partway through left the Variant's own destructor calling
// ~T() on memory that was never constructed - manifesting as a genuine
// double-free once the storage happened to hold stale, previously-freed
// bytes. Surviving to the CHECK() calls below (rather than crashing or
// silently corrupting the heap) is the regression guard.
TEST_CASE("Variant<Ts...>'s std::in_place_type_t<T> constructor stays exception-safe when "
          "T's constructor throws") {
    struct Thrower {
        int* ptr = nullptr;
        explicit Thrower(bool should_throw) {
            if (should_throw) {
                throw std::runtime_error("boom");
            }
            ptr = new int[4];
        }
        Thrower(Thrower&& other) noexcept(false) : ptr(other.ptr) {
            other.ptr = nullptr;
        }
        ~Thrower() {
            delete[] ptr;
        }
    };
    using V = niches::Variant<bool, Thrower>;
    static_assert(V::Layout::needs_valueless);

    // Succeeds first, so a genuine heap-owning object actually goes
    // through the safe (temporary-then-move) construction path once
    // without incident before testing the failure case.
    {
        auto v = V(std::in_place_type<Thrower>, false);
        CHECK(v.holds<Thrower>());
        CHECK(!v.valueless_by_exception());
    }

    CHECK_THROWS_AS(V(std::in_place_type<Thrower>, true), std::runtime_error);
}

namespace throw_on_move {
    // A move constructor that throws on demand (toggled via a shared
    // flag), so assignment-time failure - as opposed to fresh-
    // construction-time failure, already covered above - can be
    // exercised precisely and deterministically. Namespace-scoped
    // (rather than a TEST_CASE-local struct) purely because a local
    // class can't have a static data member.
    struct ThrowOnMove {
        static inline bool next_move_throws = false;
        int tag;
        explicit ThrowOnMove(int t) : tag(t) {
        }
        ThrowOnMove(ThrowOnMove&& other) noexcept(false) : tag(other.tag) {
            if (next_move_throws) {
                next_move_throws = false;
                throw std::runtime_error("move boom");
            }
        }
        ThrowOnMove& operator=(ThrowOnMove&&) noexcept(false) = default;
        bool operator==(const ThrowOnMove& o) const {
            return tag == o.tag;
        }
    };
} // namespace throw_on_move

TEST_CASE("Variant<Ts...> move-assignment becomes valueless_by_exception() if the new "
          "value's move constructor throws, rather than leaving the just-destroyed old "
          "value's stale tag behind") {
    using namespace throw_on_move;
    using V = niches::Variant<bool, ThrowOnMove>;
    static_assert(V::Layout::needs_valueless);

    // Both constructed with next_move_throws still false (the default),
    // so neither construction itself is what's under test here.
    auto source = V(std::in_place_type<ThrowOnMove>, ThrowOnMove(7));
    auto target = V(std::in_place_type<ThrowOnMove>, ThrowOnMove(1));

    ThrowOnMove::next_move_throws = true;
    CHECK_THROWS_AS(target = std::move(source), std::runtime_error);
    CHECK(target.valueless_by_exception());
    CHECK(target.index() == niches::variant_npos);

    // Moving *from* an already-valueless source never attempts any
    // construction at all, so it can never throw regardless of
    // next_move_throws still being set.
    auto another = V(std::in_place_type<bool>, false);
    another = std::move(target);
    CHECK(another.valueless_by_exception());
    ThrowOnMove::next_move_throws = false;

    // The Variant remains perfectly usable afterward - assigning a
    // fresh value clears the valueless state.
    another = V(std::in_place_type<bool>, true);
    CHECK(!another.valueless_by_exception());
    CHECK(another.holds<bool>());
}

TEST_CASE("Variant<Ts...> self-move-assignment (v = std::move(v)) is a safe no-op") {
    using V = niches::Variant<int, bool>;

    auto v = V(std::in_place_type<int>, 42);
    v = std::move(v);
    CHECK(v.holds<int>());
    v.if_let<int>([](int& i) { CHECK(i == 42); });

    auto v2 = V(std::in_place_type<bool>, true);
    v2 = std::move(v2);
    CHECK(v2.holds<bool>());
    v2.if_let<bool>([](bool& b) { CHECK(b); });
}

TEST_CASE("Variant<Ts...> supports copy construction/assignment when every alternative is "
          "copy-constructible, independent of the original after copying") {
    struct Point {
        double x, y;
        bool valid;
    };
    using V = niches::Variant<Point, int>;
    static_assert(std::is_copy_constructible_v<V>);
    static_assert(std::is_copy_assignable_v<V>);

    auto v1 = V(std::in_place_type<Point>, Point{1.0, 2.0, true});
    auto v2 = v1;
    CHECK(v2.holds<Point>());
    v2.if_let<Point>([](Point& p) { CHECK(p.x == 1.0); });
    v1.if_let<Point>([](Point& p) { p.x = 99.0; });
    v2.if_let<Point>([](Point& p) { CHECK(p.x == 1.0); }); // copy unaffected by mutating v1

    auto v3 = V(std::in_place_type<int>, 5);
    v3 = v1;
    CHECK(v3.holds<Point>());
    v3.if_let<Point>([](Point& p) { CHECK(p.x == 99.0); });
}

TEST_CASE("Variant<Ts...> is not copyable when any alternative isn't copy-constructible, but "
          "remains movable") {
    struct MoveOnly {
        int v;
        explicit MoveOnly(int v) : v(v) {
        }
        MoveOnly(const MoveOnly&) = delete;
        MoveOnly(MoveOnly&&) = default;
    };
    using V = niches::Variant<MoveOnly, int>;
    static_assert(!std::is_copy_constructible_v<V>);
    static_assert(!std::is_copy_assignable_v<V>);
    static_assert(std::is_move_constructible_v<V>);
    CHECK(true);
}

TEST_CASE("Variant<Ts...> copying a reference alternative copies the pointer - both copies "
          "refer to the same referent") {
    using V = niches::Variant<int&, double>;
    int x = 10;
    auto v1 = V(std::in_place_type<int&>, x);
    auto v2 = v1;
    v2.if_let<int&>([&](int& r) {
        CHECK(&r == &x);
        r = 20;
    });
    CHECK(x == 20);
}

TEST_CASE("Variant<Ts...>::swap() uses the same-alternative fast path (via the payload's own "
          "swap) when both hold the same alternative, and a move-based exchange otherwise, "
          "including self-swap and the ADL free swap()") {
    struct Point {
        double x, y;
        bool valid;
    };
    using V = niches::Variant<Point, int>;

    auto a = V(std::in_place_type<Point>, Point{1.0, 2.0, true});
    auto b = V(std::in_place_type<Point>, Point{3.0, 4.0, false});
    a.swap(b);
    a.if_let<Point>([](Point& p) { CHECK(p.x == 3.0); });
    b.if_let<Point>([](Point& p) { CHECK(p.x == 1.0); });

    auto c = V(std::in_place_type<Point>, Point{5.0, 6.0, true});
    auto d = V(std::in_place_type<int>, 42);
    c.swap(d);
    CHECK(c.holds<int>());
    CHECK(d.holds<Point>());
    c.if_let<int>([](int& i) { CHECK(i == 42); });
    d.if_let<Point>([](Point& p) { CHECK(p.x == 5.0); });

    auto e = V(std::in_place_type<int>, 7);
    e.swap(e);
    CHECK(e.holds<int>());
    e.if_let<int>([](int& i) { CHECK(i == 7); });

    auto f = V(std::in_place_type<int>, 1);
    auto g = V(std::in_place_type<int>, 2);
    using niches::swap;
    swap(f, g);
    f.if_let<int>([](int& i) { CHECK(i == 2); });
    g.if_let<int>([](int& i) { CHECK(i == 1); });
}

TEST_CASE("Variant<Ts...>::operator==/!= compare by index first, then value - differing "
          "alternatives are always unequal regardless of value") {
    struct Point {
        double x, y;
        bool valid;
        bool operator==(const Point&) const = default;
    };
    using V = niches::Variant<Point, int>;

    auto a = V(std::in_place_type<int>, 10);
    auto b = V(std::in_place_type<int>, 10);
    auto c = V(std::in_place_type<int>, 11);
    auto d = V(std::in_place_type<Point>, Point{1, 2, true});
    CHECK(a == b);
    CHECK(a != c);
    CHECK(a != d);
    CHECK_FALSE(a == d);
}

TEST_CASE("Variant<Ts...>::operator<=> orders by index first, then value within a shared "
          "index - mirroring both std::variant's own ordering and a plain enum's underlying-"
          "value ordering") {
    struct Point {
        double x, y;
        bool valid;
        auto operator<=>(const Point&) const = default;
        bool operator==(const Point&) const = default;
    };
    using V = niches::Variant<Point, int>;

    auto a = V(std::in_place_type<int>, 10);
    auto b = V(std::in_place_type<int>, 11);
    auto c = V(std::in_place_type<Point>, Point{0, 0, false});
    CHECK((a <=> b) < 0);
    CHECK((b <=> a) > 0);
    CHECK((a <=> a) == 0);
    CHECK((c <=> a) < 0); // Point's index (0) sorts before int's index (1)
    CHECK((a <=> c) > 0);
}

TEST_CASE("Variant<Ts...> valueless_by_exception() interacts correctly with comparison and "
          "swap - two valueless Variants compare equal, and swapping a valueless Variant "
          "with a live one correctly exchanges which side is valueless") {
    using namespace throw_on_move;
    using V = niches::Variant<bool, ThrowOnMove>;
    static_assert(V::Layout::needs_valueless);

    auto make_valueless = [](int tag) {
        auto source = V(std::in_place_type<ThrowOnMove>, ThrowOnMove(tag));
        auto v = V(std::in_place_type<bool>, true);
        ThrowOnMove::next_move_throws = true;
        try {
            v = std::move(source);
        } catch (const std::runtime_error&) {
        }
        return v;
    };

    auto p = make_valueless(1);
    auto q = make_valueless(2);
    CHECK(p.valueless_by_exception());
    CHECK(q.valueless_by_exception());
    CHECK(p == q); // both valueless - equal regardless of what made them so

    auto live = V(std::in_place_type<bool>, false);
    p.swap(live);
    CHECK(!p.valueless_by_exception());
    CHECK(live.valueless_by_exception());
    p.if_let<bool>([](bool& b) { CHECK(!b); });
}

TEST_CASE("Variant<Ts...> is usable as a std::unordered_set key via the std::hash "
          "specialization, hashing consistently with operator==") {
    using V = niches::Variant<int, bool>;
    std::unordered_set<V> s;
    s.insert(V(std::in_place_type<int>, 1));
    s.insert(V(std::in_place_type<int>, 2));
    s.insert(V(std::in_place_type<int>, 1)); // duplicate - must not grow the set
    CHECK(s.size() == 2);
    s.insert(V(std::in_place_type<bool>, true));
    CHECK(s.size() == 3);
    CHECK(s.count(V(std::in_place_type<int>, 1)) == 1);
    CHECK(s.count(V(std::in_place_type<int>, 3)) == 0);
}

TEST_CASE("Variant<Ts...> where every alternative is empty collapses storage_ entirely - "
          "sizeof matches a hand-rolled enum with the same alternative count, not a wasted "
          "extra payload byte on top of the discriminant") {
    struct EmptyA {
        bool operator==(const EmptyA&) const = default;
    };
    struct EmptyB {
        bool operator==(const EmptyB&) const = default;
    };
    struct EmptyC {
        bool operator==(const EmptyC&) const = default;
    };
    using V = niches::Variant<EmptyA, EmptyB, EmptyC>;

    static_assert(niches::VariantLayout<EmptyA, EmptyB, EmptyC>::all_payloads_empty);
    static_assert(!V::is_niche_optimized); // no empty alternative can ever donate a niche
    CHECK(sizeof(V) == 1);

    auto a = V(std::in_place_type<EmptyA>);
    auto b = V(std::in_place_type<EmptyB>);
    auto c = V(std::in_place_type<EmptyC>);
    CHECK(a.holds<EmptyA>());
    CHECK(b.holds<EmptyB>());
    CHECK(c.holds<EmptyC>());
    CHECK(a.index() == 0);
    CHECK(b.index() == 1);
    CHECK(c.index() == 2);

    auto moved = std::move(a);
    CHECK(moved.holds<EmptyA>());

    auto copied = b;
    CHECK(copied.holds<EmptyB>());
    CHECK(copied == b);
    CHECK(copied != c);

    b.emplace<EmptyC>();
    CHECK(b.holds<EmptyC>());
}

TEST_CASE("Variant<Ts...> nesting an all-empty Variant inside another Variant still collapses "
          "to a single byte - the outer Variant reuses the inner's own spare tag patterns as "
          "its niche, exactly like Option<Option<T>> nesting for free") {
    struct Empty1 {};
    struct Empty2 {};
    struct Empty3 {};
    struct Empty4 {};
    struct Empty5 {};
    struct Empty6 {};
    using Inner = niches::Variant<Empty4, Empty5, Empty6>;
    using Outer = niches::Variant<Inner, Empty1, Empty2, Empty3>;

    static_assert(niches::VariantLayout<Empty4, Empty5, Empty6>::all_payloads_empty);
    CHECK(sizeof(Inner) == 1);
    CHECK(sizeof(Outer) == 1);
    CHECK(Outer::is_niche_optimized); // composes via Inner's own spare patterns, not a new tag

    auto o1 = Outer(std::in_place_type<Inner>, Inner(std::in_place_type<Empty5>));
    auto o2 = Outer(std::in_place_type<Empty1>);
    auto o3 = Outer(std::in_place_type<Empty2>);
    auto o4 = Outer(std::in_place_type<Empty3>);
    CHECK(o1.holds<Inner>());
    CHECK(o2.holds<Empty1>());
    CHECK(o3.holds<Empty2>());
    CHECK(o4.holds<Empty3>());

    o1.if_let<Inner>([](Inner& inner) { CHECK(inner.holds<Empty5>()); });
}
