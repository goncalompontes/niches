//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_VARIANT_H
#define NICHES_VARIANT_H
#include <algorithm>
#include <array>
#include <cassert>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>

#include "niches/range.hpp"

#pragma push_macro("let")
#pragma push_macro("fn")
#pragma push_macro("self")
#undef let
#undef fn
#undef self
#define let auto
#define fn auto
#define self this

namespace niches {
    // Finds T's position among Ts...; ill-formed if T doesn't appear
    // exactly once, the same way std::variant treats an ambiguous or
    // absent alternative as a hard compile error, not a runtime concern.
    template <typename T, typename... Ts> struct IndexOf;

    template <typename T, typename... Rest> struct IndexOf<T, T, Rest...> {
        static constexpr let value = std::size_t{0};
    };

    template <typename T, typename Head, typename... Rest> struct IndexOf<T, Head, Rest...> {
        static constexpr let value = std::size_t{1} + IndexOf<T, Rest...>::value;
    };

    template <typename T, typename... Ts>
    inline constexpr let index_of_v = IndexOf<T, Ts...>::value;

    // Whether T is (exactly) one of Ts... - used to reject a bad
    // alternative with a clear, deliberate static_assert instead of
    // relying on IndexOf's incomplete-type error, which is real but
    // incidental (a side effect of no partial specialization matching an
    // empty pack, not something written to produce a good diagnostic).
    template <typename T, typename... Ts>
    inline constexpr let is_alternative_v = (std::is_same_v<T, Ts> || ...);

    // Whether every type in Ts... is distinct from every other. Rejecting
    // duplicates outright (rather than adding index-based accessors the
    // way std::variant does to disambiguate them) is the right call here:
    // this library's public API is entirely type-based (the
    // std::in_place_type_t<T> constructor/holds<T>/get<T>()), so a
    // duplicate type would permanently strand
    // its second occurrence's index, unreachable through any public
    // accessor.
    template <typename... Ts> struct AllDistinct;

    template <> struct AllDistinct<> {
        static constexpr let value = true;
    };

    template <typename Head, typename... Rest> struct AllDistinct<Head, Rest...> {
        static constexpr let value =
            !(std::is_same_v<Head, Rest> || ...) && AllDistinct<Rest...>::value;
    };

    template <typename... Ts> inline constexpr let all_distinct_v = AllDistinct<Ts...>::value;

    // How a Ts... entry is actually represented in Variant's shared
    // storage buffer: unchanged for an object type, but a reference type
    // has no object representation of its own (can't be placement-new'd,
    // and sizeof/alignof on a reference type yield the *referent's*
    // size/alignment per the standard, not a pointer's) - so a reference
    // alternative is stored as a pointer to its referent instead. Every
    // sizeof/alignof computation over an alternative type in this file
    // must go through this, not sizeof(T)/alignof(T) directly, or it
    // silently computes the wrong donor/storage size for any reference
    // alternative.
    template <typename T>
    using StorageRepresentation =
        std::conditional_t<std::is_reference_v<T>, std::remove_reference_t<T>*, T>;

    // How much room an alternative's payload actually needs when deciding
    // whether it fits around a donor's niche field. An empty class type
    // (e.g. None, or any other zero-sized marker) carries no data of its
    // own once the niche/tag has already identified which alternative is
    // active - but sizeof(T) is always at least 1 per the standard's "no
    // two objects share an address" rule, which would wrongly report it
    // as not fitting in storage that's otherwise fully consumed by the
    // donor (e.g. Variant<Some<bool>, None>, where the donor's own single
    // byte IS the entire storage_size). Treating an empty alternative as
    // needing 0 bytes instead is what actually makes fits_around_niche's
    // "fits before offset 0" check trivially true for it, matching that
    // it truly occupies nothing.
    template <typename T>
    inline constexpr let effective_payload_size = std::is_empty_v<T> ? std::size_t{0} : sizeof(T);

    // Mirrors std::variant_npos - the index() a Variant<Ts...> reports
    // while valueless_by_exception(), never a real alternative's index
    // (index_of_v is always < sizeof...(Ts), an astronomically smaller
    // value than this for any realistic alternative count).
    inline constexpr let variant_npos = static_cast<std::size_t>(-1);

    // Whether Variant<Ts...> needs to reserve a "valueless" state at all -
    // true only when some alternative's move or copy construction could
    // actually throw. When false, every construct<T>(Args...) call this
    // Variant ever makes is required (via a static_assert at the call
    // site) to be nothrow, so there's genuinely no window where a throw
    // could leave the Variant without a live value - no extra state, no
    // extra branch, no extra niche/discriminant capacity, matching this
    // library's original zero-overhead design exactly for the common case
    // of plain, nothrow-movable payloads.
    //
    // Copy-throwing only counts when Ts... actually supports copying at
    // all (some alternative not being copy-constructible just means this
    // Variant has no copy constructor/assignment to begin with - see
    // Variant's own requires clauses - so a throwing copy that can never
    // be invoked isn't a real exception-safety risk).
    template <typename... Ts>
    inline constexpr let needs_valueless_v = !(std::is_nothrow_move_constructible_v<Ts> && ...) ||
                                             ((std::is_copy_constructible_v<Ts> && ...) &&
                                              !(std::is_nothrow_copy_constructible_v<Ts> && ...));

    // Which of Ts... is the "donor": the largest by sizeof, first one found
    // on a tie - mirroring rustc's own primary heuristic of searching the
    // largest variant's fields for a usable niche, rather than an
    // exhaustive search over every variant.
    template <typename... Ts> constexpr fn donor_index() -> std::size_t {
        let sizes = std::array{sizeof(StorageRepresentation<Ts>)...};
        let best = std::size_t{0};
        for (let i = std::size_t{1}; i < sizeof...(Ts); ++i) {
            if (sizes[i] > sizes[best]) {
                best = i;
            }
        }
        return best;
    }

    // Whether Variant<Ts...> can drop its explicit discriminant entirely.
    // Two distinct reasons this can happen: (1) a single alternative has
    // nothing to discriminate at all - it's unconditionally active, so
    // zero discriminant bits are ever needed regardless of whether that
    // alternative has a niche of its own; (2) for two or more
    // alternatives, the donor must have a niche with enough spare values
    // for every other alternative (one reserved sentinel each), and each
    // of those other alternatives must individually fit around the
    // donor's niche field without overlapping it. Mirrors rustc's
    // tagged-vs-niche-filling layout decision for (2) - this doesn't yet
    // implement the niche-optimized storage itself, just the compile-time
    // decision of whether it's possible.
    template <typename... Ts> struct VariantLayout {
        static constexpr let storage_size = std::max({sizeof(StorageRepresentation<Ts>)...});
        static constexpr let storage_align = std::max({alignof(StorageRepresentation<Ts>)...});
        static constexpr let donor = donor_index<Ts...>();
        using Donor = std::tuple_element_t<donor, std::tuple<Ts...>>;

        // Whether every alternative is a zero-size empty type. A
        // reference alternative's StorageRepresentation is always the
        // pointer it's actually stored as - never empty - so this can
        // only be true when Ts... is entirely non-reference, genuinely
        // empty types. Lets storage_ collapse to the same zero-size Unit
        // placeholder DiscriminantStorage already uses below, rather than
        // reserving a real byte no alternative ever writes to (see the
        // class's own storage_ declaration). Deliberately independent of
        // niche_optimizable: an empty type structurally can never donate
        // a niche (nothing inside it for find_niche to find - see
        // range.hpp), so the two are mutually exclusive whenever
        // sizeof...(Ts) > 1. The only overlap is the single-alternative,
        // no-valueless-needed case, where this is a no-op - that case is
        // already minimal regardless (sizeof(Variant<T>) bottoms out at
        // the language's own "every complete object type is at least 1
        // byte" floor either way).
        static constexpr let all_payloads_empty =
            ((effective_payload_size<StorageRepresentation<Ts>> == 0) && ...);

        // Whether this Variant needs to be able to represent a
        // "valueless" state - see needs_valueless_v above - and, when it
        // does, how many extra distinct states that costs on top of
        // sizeof...(Ts): exactly one, a single reserved pattern beyond
        // every alternative's own tag/sentinel.
        static constexpr let needs_valueless = needs_valueless_v<Ts...>;
        static constexpr let extra_states = needs_valueless ? std::size_t{1} : std::size_t{0};

        template <std::size_t I = 0> static constexpr fn all_others_fit(Range niche) -> bool {
            if constexpr (I >= sizeof...(Ts)) {
                return true;
            } else if constexpr (I == donor) {
                return all_others_fit<I + 1>(niche);
            } else {
                using T = StorageRepresentation<std::tuple_element_t<I, std::tuple<Ts...>>>;
                return fits_around_niche(effective_payload_size<T>, alignof(T), niche,
                                         storage_size) &&
                       all_others_fit<I + 1>(niche);
            }
        }

        // The sizeof...(Ts) == 1 branch must come first and short-circuit
        // unconditionally when a valueless state isn't needed: that's the
        // one case where niche_optimizable can be true even though the
        // donor has no niche of its own (e.g. Variant<int> - int has no
        // niche, but a single alternative is unconditionally active, so
        // there's nothing to discriminate regardless). When a valueless
        // state IS needed, even a single-alternative Variant needs at
        // least one spare pattern to represent it, so it falls through to
        // the same niche-availability check as the multi-alternative
        // case below (available() >= extra_states, i.e. >= 1) - a real,
        // if narrow, deviation from "single alternative is always free"
        // for this specific combination (a lone alternative whose move or
        // copy can throw, and which has no niche of its own to spare a
        // pattern from). Every other branch here assumes reaching it
        // means Niche<Donor>::has_niche is true, and Niche<Donor>::range
        // only exists as a member when that's the case.
        static constexpr let niche_optimizable = [] {
            if constexpr (sizeof...(Ts) == 1 && !needs_valueless) {
                return true;
            } else if constexpr (!Niche<Donor>::has_niche) {
                return false;
            } else {
                constexpr let niche = Niche<Donor>::range;
                return available(niche) >= sizeof...(Ts) - 1 + extra_states &&
                       all_others_fit<0>(niche);
            }
        }();
    };

    // How wide Discriminant needs to be: at least enough bytes to
    // represent Count distinct values (0..Count-1), but never narrower
    // than Align. A discriminant narrower than the payload's own
    // alignment requirement leaves the compiler to insert real, dead
    // padding between them to satisfy it - bytes the library never
    // touches and can't safely claim any meaning for (see the
    // padding-as-niche discussion this project already had: reading
    // meaning into ordinary compiler-inserted padding is unsound, since
    // nothing guarantees its contents are stable). Widening the
    // discriminant to Align bytes instead consumes exactly the same
    // total space - it was going to be spent either way, as real
    // discriminant + padding, or as one wider discriminant - but now
    // every one of those bytes is under the library's own control (only
    // 0..Count-1 is ever written), so whatever's left over is a genuine,
    // soundly-derived niche via Niche<Variant<Ts...>> below, not
    // unclaimed dead space. Confirmed this isn't a novel idea - rustc
    // does the exact same thing (e.g. widening a tag to 4 bytes
    // specifically to sit flush with a 4-byte-aligned payload and avoid
    // padding). Capped at 8 bytes: no standard integer type goes wider,
    // so an alternative aligned beyond 8 (rare - needs an over-aligned
    // or exotic type) may still leave some residual padding, same as
    // before this existed for that case, never worse.
    // The Count <= (1 << 32) check must shift within std::uint64_t, not
    // std::size_t: on a genuinely 32-bit target (confirmed by actually
    // cross-compiling to arm-none-eabi, not just reasoned about - see the
    // regression test using this), std::size_t is only 32 bits wide, and
    // shifting a 32-bit value by 32 is undefined behavior (the shift
    // amount must be strictly less than the operand's own width) - GCC
    // hard-errors on it outright once the branch is actually evaluated,
    // rather than silently miscomputing. std::uint64_t is fixed at 64
    // bits by <cstdint>'s own guarantee regardless of the target's native
    // size_t, so the shift - and Count's promotion into that comparison -
    // stays well-defined on every target.
    template <std::size_t Count, std::size_t Align>
    constexpr fn discriminant_width() -> std::size_t {
        constexpr let min_for_count = Count <= 256     ? std::size_t{1}
                                      : Count <= 65536 ? std::size_t{2}
                                      : std::uint64_t{Count} <= std::uint64_t{1} << 32
                                          ? std::size_t{4}
                                          : std::size_t{8};
        return min_for_count > Align ? min_for_count : Align;
    }

    template <std::size_t Count, std::size_t Align>
    using DiscriminantType = std::conditional_t<
        discriminant_width<Count, Align>() <= 1, std::uint8_t,
        std::conditional_t<discriminant_width<Count, Align>() <= 2, std::uint16_t,
                           std::conditional_t<discriminant_width<Count, Align>() <= 4,
                                              std::uint32_t, std::uint64_t>>>;

    // Implementation detail for match()'s overload-set dispatch (the
    // classic "overloaded lambda" idiom): combines any number of callables
    // into one type whose operator() overload set is the union of theirs,
    // so ordinary C++ overload resolution picks whichever one best matches
    // the alternative currently being visited (including preferring a
    // specific-type lambda over a generic auto&-taking catch-all, when
    // both are present).
    namespace detail {
        template <typename... Fns> struct Overloaded : Fns... {
            using Fns::operator()...;
        };
        template <typename... Fns> Overloaded(Fns...) -> Overloaded<Fns...>;
    } // namespace detail

    // The type match()/if_let() closures receive for alternative T: plain
    // T& (and const T&), relying on ordinary reference-collapsing rather
    // than an explicit is_reference_v branch - deliberately NOT written as
    // conditional_t<is_reference_v<T>, T, T&>, which looks equivalent but
    // is wrong for T = U&&: T& there would need to collapse U&& & to U&
    // (a plain T& already does this correctly), whereas the conditional's
    // "T itself when already a reference" branch would wrongly hand back
    // U&& - but payload_ref() always yields an lvalue (dereferencing a
    // pointer is always an lvalue), so a closure parameter typed U&&
    // could never even bind to it. Mirrors how get<T>() used to collapse
    // reference-typed alternatives before it was removed in favor of
    // match()/if_let().
    template <typename T> using MatchArg = T&;
    template <typename T> using ConstMatchArg = const T&;

    // What match()/if_let() closures receive when called on an rvalue
    // Variant (match() &&, e.g. std::move(v).match(...)): T&& for a
    // plain value alternative, so the closure can genuinely move it out
    // of storage - but NOT for a reference-typed alternative (T = U& or
    // U&&), which stays MatchArg<T> (the same plain lvalue the &/const&
    // overloads already hand back). A reference alternative was never
    // owned by the Variant to begin with (just a pointer to an external
    // referent), so the Variant's own rvalue-ness doesn't make moving it
    // meaningful - and mechanically it CAN'T be moved through this path
    // anyway: payload_ref() always yields an lvalue (dereferencing a
    // pointer is always an lvalue) regardless of T's own reference-ness,
    // so passing it unmoved is the only expression that can actually
    // bind to whatever type is chosen here. Deliberately NOT plain T&&
    // for every T: T=U&& would collapse to U&& (both rvalue), and a
    // closure declared to take U&& could never bind to that still-lvalue
    // expression - confirmed empirically before relying on this.
    template <typename T>
    using RvalueMatchArg = std::conditional_t<std::is_reference_v<T>, MatchArg<T>, T&&>;

    // What match()/if_let() closures receive for alternative T, given the
    // deduced Self of a `this Self&&` (deducing-this) parameter: Self is
    // exactly Variant&, const Variant&, Variant&&, or (calling std::move()
    // on a const Variant) const Variant&&, one specific type per actual
    // call site - never more than one, unlike the old &/const&/&&
    // overload trio this replaced, where a mutable lvalue made both the &
    // and const& overloads simultaneously viable. Constness is checked
    // first and wins outright (a const rvalue is never moved from - there
    // was never a valid move-from-const path even under the old &&
    // overload, which simply wasn't callable on a const object at all).
    template <typename Self, typename T>
    using SelfMatchArg = std::conditional_t<
        std::is_const_v<std::remove_reference_t<Self>>, ConstMatchArg<T>,
        std::conditional_t<std::is_lvalue_reference_v<Self>, MatchArg<T>, RvalueMatchArg<T>>>;

    // A general tagged union over Ts..., correct for any combination of
    // alternative types. When VariantLayout<Ts...>::niche_optimizable is
    // true, storage drops its discriminant field entirely - either because
    // a single alternative is unconditionally active (nothing to
    // discriminate, regardless of whether it has a niche of its own - e.g.
    // Variant<int>), or because it reuses the donor alternative's own
    // niche field as the tag: the donor's own valid pattern means "the
    // donor is active", and each other alternative gets one reserved
    // sentinel pattern (drawn from the niche's spare values via
    // nth_spare_value) written into that same field, with its payload
    // placed immediately before or after the niche field per
    // fits_around_niche's decision. Otherwise, storage keeps an explicit
    // discriminant, shrunk to the smallest type that
    // fits sizeof...(Ts) values - and even then, Niche<Variant<Ts...>>
    // below still exposes whatever spare patterns that shrunk field has
    // left as a niche of its own.
    template <typename... Ts> class Variant {
        public:
        static_assert(all_distinct_v<Ts...>,
                      "Variant<Ts...> requires all alternative types to be distinct");
        static_assert(!(std::is_void_v<Ts> || ...), "Variant<Ts...> alternatives cannot be void");

        // Layout declared first so Discriminant can reference
        // Layout::storage_align - VariantLayout<Ts...> is a separate,
        // already-fully-instantiated type by this point, so this doesn't
        // rely on forward-referencing Variant's own, later-declared
        // storage_align member from within an earlier using-declaration.
        using Layout = VariantLayout<Ts...>;
        using Discriminant =
            DiscriminantType<sizeof...(Ts) + Layout::extra_states, Layout::storage_align>;
        static constexpr let is_niche_optimized = Layout::niche_optimizable;

        // Constructs T in place from Args..., forwarded directly into its
        // final storage - mirrors std::variant<Ts...>(std::in_place_type<T>,
        // args...), the standard tag-constructor convention for explicit,
        // possibly-multi-argument in-place construction (this replaced an
        // earlier static create<T>(Args...) factory; a real constructor is
        // the conventional shape, and it's a strict simplification here too
        // - see the noexcept comment below). Still works for a plain value
        // (Args... = {T}, or a convertible single argument), but also
        // supports genuine in-place/multi-argument construction, with no
        // intermediate temporary. T(std::forward<Args>(args)...) is
        // parenthesized direct-initialization, which works uniformly for
        // both constructor-having types and plain aggregates only because
        // of C++20's parenthesized-aggregate-initialization - don't "fix"
        // this to brace-init, that silently changes narrowing and
        // evaluation-order behavior.
        //
        // noexcept only needs to cover constructing T itself: unlike the
        // old create<T> static factory (which returned Variant by value,
        // so a non-elided NRVO could genuinely invoke Variant's own move
        // constructor - throwable if some OTHER Ts... had a throwing move,
        // even when T itself constructed without throwing), a real
        // constructor builds directly into its own storage_ with no
        // intermediate move-out step at all.
        template <typename T, typename... Args>
            requires(!std::is_reference_v<T>)
        explicit Variant(std::in_place_type_t<T>,
                         Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>)
            : Variant() {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            self->construct<T>(std::forward<Args>(args)...);
        }

        // A reference-typed alternative can't be constructed the same
        // way - references aren't objects, so there's no T to placement-
        // new; this stores a pointer to the referent instead (see
        // construct() below). Takes T literally rather than a separately-
        // deduced forwarding reference: with a forwarding reference, the
        // deduced argument type is independent of the explicitly-given T,
        // so e.g. Variant(std::in_place_type<int&&>, some_named_lvalue)
        // would silently deduce around the mismatch and compile when it
        // should be rejected. Typing the parameter as the literal T closes
        // that for free via ordinary reference-binding rules - confirmed
        // empirically during development that both directions of mismatch
        // (lvalue where T requires &&, rvalue where T requires &) are
        // correctly rejected this way. Unconditionally noexcept: binding a
        // reference can't throw, and (same reasoning as the overload
        // above) there's no move-out step left to worry about either.
        //
        // The second parameter is std::type_identity_t<T>, not a bare T:
        // with T appearing in both the tag (std::in_place_type_t<T>) and
        // a second, independently-deduced parameter, deduction runs
        // against BOTH occurrences and requires them to agree - and for
        // T = int&, an lvalue argument x deduces T=int& from the tag but
        // T=int from a bare "T referent" parameter (deduction through a
        // non-reference parameter form strips the reference), a genuine
        // conflict rejected outright rather than silently picked one way
        // or the other - confirmed empirically. type_identity_t<T> makes
        // this parameter a non-deduced context, so T is established solely
        // by the explicit tag argument, then substituted here unchanged.
        template <typename T>
            requires std::is_reference_v<T>
        explicit Variant(std::in_place_type_t<T>, std::type_identity_t<T> referent) noexcept
            : Variant() {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            self->construct<T>(std::forward<T>(referent));
        }

        // Direct single-value construction: Variant<Ts...>(value) or Variant<Ts...>{value} for a
        // value that IS exactly one of Ts..., without the std::in_place_type_t<T> tag. Constrained
        // via is_alternative_v (exact type match, std::remove_cvref_t<T> literally equal to some
        // Ts) rather than a broader is_constructible_v check, specifically so this can never
        // introduce ambiguity: if it accepted anything merely convertible to some Ts, two
        // different alternatives could plausibly both claim the same argument - the classic
        // multi-alternative-converting-constructor footgun std::variant's own equivalent
        // constructor needs a much heavier "best match via an imaginary overload set" rule to
        // guard against. Exact-type matching sidesteps that entirely: at most one Ts can ever
        // equal std::remove_cvref_t<T>, since AllDistinct<Ts...> (the static_assert at the top of
        // this class) already guarantees no duplicates - so is_alternative_v is trivially
        // unambiguous by construction, no overload-resolution machinery required.
        //
        // Also never collides with the copy/move constructors above/below: Variant<Ts...> itself
        // is essentially never one of its own Ts... (nesting a Variant as its own alternative is
        // legal but not a case this needs to special-case away), so is_alternative_v rejects it
        // for that T and copy/move resolve exactly as they did before this existed.
        //
        // std::remove_cvref_t<T> is never itself a reference type, so this can't reach a
        // reference-typed alternative (T = U& or U&&) - those still require the tag-based
        // constructor above, which needs the explicit tag to apply the reference-specific
        // deduction/binding rules (see its own comment); that's an accepted, narrow limitation,
        // not an oversight.
        //
        // Explicit, not implicit: same reasoning as this project's Option<T>/Result<T,E>
        // single-value constructors elsewhere in this codebase - a silent implicit conversion
        // (e.g. a function returning Variant<Ts...> via `return some_value;`, or a bare T
        // accepted where a Variant<Ts...> parameter is expected) is exactly the kind of surprise
        // this stays explicit to avoid. Variant<Ts...>{value} at the call site is still one
        // token shorter than the std::in_place_type_t<T> form for the common case of wrapping a
        // single already-built value, without opening that door.
        template <typename T>
            requires is_alternative_v<std::remove_cvref_t<T>, Ts...>
        explicit Variant(T&& value) noexcept(
            std::is_nothrow_constructible_v<std::remove_cvref_t<T>, T>)
            : Variant(std::in_place_type<std::remove_cvref_t<T>>, std::forward<T>(value)) {
        }

        // Only offered at all when every alternative is copy-
        // constructible - this library's public API is entirely type-
        // based, and a reference alternative copies as a pointer copy
        // (see copy_construct_at), so there's nothing structural
        // blocking it the way move-only semantics normally would; it's
        // purely conditional on the payload types themselves. Delegates
        // to the private default constructor for the same reason the
        // move constructor does below - see its own comment.
        Variant(const Variant& other) noexcept((std::is_nothrow_copy_constructible_v<Ts> && ...))
            requires(std::is_copy_constructible_v<Ts> && ...)
            : Variant() {
            self->copy_construct_from(other);
        }

        fn operator=(const Variant& other) noexcept((std::is_nothrow_copy_constructible_v<Ts> &&
                                                     ...))
            ->Variant&
            requires(std::is_copy_constructible_v<Ts> && ...)
        {
            if (self != &other) {
                self->destroy();
                if constexpr (Layout::needs_valueless) {
                    self->mark_valueless();
                }
                self->copy_construct_from(other);
            }
            return *self;
        }

        // Delegates to the private default constructor rather than
        // leaving storage_ untouched before move_construct_from runs:
        // Variant()'s body already establishes the safe valueless
        // baseline when needed (see its own comment) - without that, a
        // throw partway through move_construct_from here (only possible
        // when needs_valueless, from a Ts... whose move can genuinely
        // throw) would leave storage_'s indeterminate bytes to be
        // misread as some alternative's tag once this half-constructed
        // Variant's destructor runs during unwinding, the exact same
        // hazard the std::in_place_type_t<T> constructor guards against.
        Variant(Variant&& other) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...))
            : Variant() {
            self->move_construct_from(other);
        }

        // Marks self valueless immediately after destroying the old
        // value, before attempting to construct the new one - the old
        // value is gone either way at this point, so this is always a
        // safe state to be in, and it closes the same window construct<T>
        // guards against for its own construction, one level up: without
        // this, a throw inside move_construct_from (again, only possible
        // when needs_valueless) would leave self's discriminant/niche
        // bytes still pointing at the just-destroyed old alternative,
        // and the next time self is destroyed (e.g. when its own scope
        // ends), that stale tag would drive a second, genuine double-free
        // of the same already-destroyed object.
        fn operator=(Variant&& other) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...))
            ->Variant& {
            if (self != &other) {
                self->destroy();
                if constexpr (Layout::needs_valueless) {
                    self->mark_valueless();
                }
                self->move_construct_from(other);
            }
            return *self;
        }

        ~Variant() {
            self->destroy();
        }

        fn index() const noexcept -> std::size_t {
            return self->active_index();
        }

        // Mirrors std::variant<Ts...>::valueless_by_exception(): true
        // only for a Variant that reserves the extra state to begin with
        // (Layout::needs_valueless) and is currently in it - a Variant
        // where every alternative's move (and, if copyable, copy) is
        // nothrow can never actually reach this, so it's a compile-time
        // constant false there, not a runtime check.
        fn valueless_by_exception() const noexcept -> bool {
            if constexpr (Layout::needs_valueless) {
                return self->active_index() == variant_npos;
            } else {
                return false;
            }
        }

        // Mirrors std::variant<Ts...>::swap: the same-alternative case
        // swaps the underlying values directly via their own swap (ADL,
        // falling back to std::swap) rather than exchanging whole
        // Variants - both cheaper and, for types with their own
        // specialized swap, whatever exception guarantee that provides.
        // Different alternatives (or either side valueless) fall back to
        // a plain move-based three-way exchange, relying on Variant's
        // own move constructor/assignment - already exception-safe via
        // the valueless mechanism above, so this doesn't need its own
        // separate safety net.
        fn swap(Variant& other) noexcept((std::is_nothrow_swappable_v<Ts> && ...) &&
                                         (std::is_nothrow_move_constructible_v<Ts> && ...))
            -> void {
            if (self == &other) {
                return;
            }
            let self_active = self->active_index();
            let other_active = other.active_index();
            if (self_active == other_active) {
                if constexpr (Layout::needs_valueless) {
                    if (self_active == variant_npos) {
                        return;
                    }
                }
                self->swap_same_index<0>(other, self_active);
                return;
            }
            Variant tmp(std::move(other));
            other = std::move(*self);
            *self = std::move(tmp);
        }

        // Replaces the active alternative in place, possibly switching to
        // a different T entirely - unlike
        // `*self = Variant(std::in_place_type<T>, args...)`,
        // this never builds a whole extra Variant just to move-assign it
        // in: construct<T> below writes directly into self->storage_, so
        // the only bytes touched are the old payload's (destroy) and the
        // new one's (construct), not the full storage_size in between.
        // Matters when Ts... has a large alternative and switching types
        // happens somewhere hot - for small/cheap alternatives the two
        // approaches are equivalent modulo an elided move.
        //
        // Old value is destroyed first, then (when needs_valueless) self
        // is marked valueless before attempting construction - exactly
        // the same ordering operator=(Variant&&) uses and for the same
        // reason: the old value is gone either way at that point, so it's
        // always a safe state to be in, and it closes the same throw-
        // during-construction window construct<T>'s own tiers already
        // guard from the other side.
        template <typename T, typename... Args>
            requires(!std::is_reference_v<T>)
        fn emplace(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...> &&
                                            (std::is_nothrow_move_constructible_v<Ts> && ...))
            -> T& {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            self->destroy();
            if constexpr (Layout::needs_valueless) {
                self->mark_valueless();
            }
            self->construct<T>(std::forward<Args>(args)...);
            return self->payload_ref<index_of_v<T, Ts...>>();
        }

        // Reference-alternative counterpart, same reasoning as the
        // std::in_place_type_t<T> constructor's own reference overload:
        // rebinds to a new referent rather than
        // constructing anything, so there's no throw window to guard
        // here regardless of needs_valueless.
        template <typename T>
            requires std::is_reference_v<T>
        fn emplace(T referent) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...)) -> T {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            self->destroy();
            if constexpr (Layout::needs_valueless) {
                self->mark_valueless();
            }
            self->construct<T>(std::forward<T>(referent));
            return self->payload_ref<index_of_v<T, Ts...>>();
        }

        // Requires every alternative to support == (an ad-hoc concept
        // check rather than std::equality_comparable, which also demands
        // != and a handful of other things this doesn't need) - mirrors
        // std::variant<Ts...>::operator==: differing index means
        // unequal without ever touching either payload (including the
        // case where one side is valueless and the other isn't - no
        // valid index equals variant_npos, so that falls out for free),
        // and two valueless Variants of the same type compare equal to
        // each other without comparing anything else.
        fn operator==(const Variant& other) const->bool
            requires(requires(const Ts& a, const Ts& b) {
                { a == b } -> std::convertible_to<bool>;
            } && ...)
        {
            let self_active = self->active_index();
            if (self_active != other.active_index()) {
                return false;
            }
            if constexpr (Layout::needs_valueless) {
                if (self_active == variant_npos) {
                    return true;
                }
            }
            return self->equals_at<0>(other, self_active);
        }

        fn operator!=(const Variant& other) const->bool
            requires(requires(const Ts& a, const Ts& b) {
                { a == b } -> std::convertible_to<bool>;
            } && ...)
        {
            return !(*self == other);
        }

        // operator<=> is a free function below (see its own comment for
        // why it can't be a member the way ==/!= above are) - compare_at,
        // the per-index dispatch it needs, is exposed as a public method
        // for exactly that reason too.
        template <std::size_t Base, typename Ordering>
        fn compare_at(const Variant& other, std::size_t active) const -> Ordering {
            constexpr let n = sizeof...(Ts);
#define NICHES_CMP_CASE(I)                                                                         \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            return Ordering(self->payload_ref<idx>() <=> other.payload_ref<idx>());                \
        } else {                                                                                   \
            return Ordering(std::strong_ordering::equal);                                          \
        }
            switch (active) {
                NICHES_CMP_CASE(0)
                NICHES_CMP_CASE(1)
                NICHES_CMP_CASE(2)
                NICHES_CMP_CASE(3)
                NICHES_CMP_CASE(4)
                NICHES_CMP_CASE(5)
                NICHES_CMP_CASE(6)
                NICHES_CMP_CASE(7)
                NICHES_CMP_CASE(8)
                NICHES_CMP_CASE(9)
                NICHES_CMP_CASE(10)
                NICHES_CMP_CASE(11)
                NICHES_CMP_CASE(12)
                NICHES_CMP_CASE(13)
                NICHES_CMP_CASE(14)
                NICHES_CMP_CASE(15)
                NICHES_CMP_CASE(16)
                NICHES_CMP_CASE(17)
                NICHES_CMP_CASE(18)
                NICHES_CMP_CASE(19)
                NICHES_CMP_CASE(20)
                NICHES_CMP_CASE(21)
                NICHES_CMP_CASE(22)
                NICHES_CMP_CASE(23)
                NICHES_CMP_CASE(24)
                NICHES_CMP_CASE(25)
                NICHES_CMP_CASE(26)
                NICHES_CMP_CASE(27)
                NICHES_CMP_CASE(28)
                NICHES_CMP_CASE(29)
                NICHES_CMP_CASE(30)
                NICHES_CMP_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    return self->compare_at<Base + dispatch_switch_chunk, Ordering>(other, active);
                }
                return Ordering(std::strong_ordering::equal);
            }
#undef NICHES_CMP_CASE
        }

        // Only meaningful (and only ever called) when !is_niche_optimized -
        // public so Niche<Variant<Ts...>> can locate the discriminant field
        // without needing friend access. Variant<Ts...> is standard-layout
        // whenever this field actually exists (a real Discriminant member
        // plus a byte array, both private), so offsetof on it is
        // well-defined.
        static constexpr fn discriminant_offset() -> std::size_t {
            return offsetof(Variant, index_);
        }

        template <typename T> fn holds() const noexcept -> bool {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            return self->active_index() == index_of_v<T, Ts...>;
        }

        // Exhaustive visitor dispatch, std::visit-style: pass any number of
        // closures, combined into one overload set (detail::Overloaded) so
        // ordinary overload resolution picks whichever one matches the
        // alternative that's actually active (a generic auto&-taking
        // lambda works as a catch-all). Every closure must return the
        // exact same type - that becomes match()'s own return type - and
        // every alternative must be covered by some closure, both checked
        // by static_assert below rather than left as a raw, hard-to-read
        // template-instantiation failure.
        //
        // A single deducing-this (C++23) template rather than a &/const&/&&
        // overload trio: Self is deduced to exactly Variant&, const
        // Variant&, or Variant&& from the actual call site, so there is
        // only ever one candidate, and its return type is only ever
        // computed against that one Self. The old trio had a confirmed,
        // sharp edge here: on a mutable (non-const) Variant, both the &
        // and const& overloads were simultaneously viable (a non-const
        // lvalue binds to a const&-qualified member just as well as a
        // &-qualified one), so the compiler had to evaluate BOTH
        // candidates' return types to rank them - forcing a generic
        // closure's body to compile against ConstMatchArg<Ts> too, even on
        // a call that only ever used the & overload. A closure that
        // mutated its payload would then fail to compile with "assignment
        // of member in read-only object", despite being called through a
        // perfectly mutable Variant. Confirmed fixed empirically: that
        // exact repro (`v.match([](auto& p) { p.x = 1; return 0; }, ...)`
        // on a mutable Variant) now compiles.
        //
        // Real, confirmed limitation, unrelated to the above: if Ts...
        // mixes T, T&, and/or T&& of the same underlying T as distinct
        // alternatives (legal - they're different types per AllDistinct),
        // match() cannot give them separate closures. Dereferencing a
        // pointer is always an lvalue regardless of the alternative's own
        // declared reference-ness, so all three present the identical
        // MatchArg<T> argument at the call site, and detail::Overloaded
        // ends up with two identical-signature operator()s - a hard, loud,
        // ambiguous-call compile error (confirmed empirically - not a
        // silent-miscall risk). Use if_let<T> instead for that scenario; it
        // disambiguates by exact type, not by argument shape.
        template <typename Self, typename... Fns>
        fn match(this Self&& that, Fns&&... fns) noexcept(
            (std::is_nothrow_invocable_v<detail::Overloaded<std::decay_t<Fns>...>&,
                                         SelfMatchArg<Self, Ts>> &&
             ...))
            -> std::invoke_result_t<
                detail::Overloaded<std::decay_t<Fns>...>&,
                SelfMatchArg<Self, std::tuple_element_t<0, std::tuple<Ts...>>>> {
            detail::Overloaded ovl{std::forward<Fns>(fns)...};
            using R = std::invoke_result_t<
                decltype(ovl)&, SelfMatchArg<Self, std::tuple_element_t<0, std::tuple<Ts...>>>>;
            static_assert(
                (std::is_same_v<R, std::invoke_result_t<decltype(ovl)&, SelfMatchArg<Self, Ts>>> &&
                 ...),
                "match() closures must all return the same type");
            // Unlike holds<T>()/if_let<T>() (which degrade gracefully -
            // no index equals npos, so they simply report "not this
            // one"), match_dispatch_switch requires a genuinely valid
            // index; assert rather than throw to keep this usable under
            // -fno-exceptions - a Variant that never needs a valueless
            // state (the common case) can never actually trip this, so
            // it costs nothing there beyond the assert() call itself.
            assert(!that.valueless_by_exception() &&
                   "match() called on a valueless_by_exception() Variant");
            return std::forward<Self>(that).template match_dispatch_switch<0>(ovl,
                                                                              that.active_index());
        }

        // Single-branch visitor: T is given explicitly, so unlike match()
        // there's no type-based dispatch ambiguity to resolve at all - it
        // disambiguates T/T&/T&& of the same underlying type exactly where
        // match()'s overload-set approach can't. Also a single deducing-
        // this template, same reasoning (and same fixed sharp edge) as
        // match() above - this particular overload (return type always
        // void) was never actually affected by the sharp edge itself
        // (there's nothing computed from the closure's return type for the
        // compiler to rank overloads by), but unifying it too keeps every
        // ref-qualified trio in this class following one pattern.
        template <typename T, typename Self, typename Fn>
        fn if_let(this Self&& that,
                  Fn&& func) noexcept(std::is_nothrow_invocable_v<Fn&, SelfMatchArg<Self, T>>)
            -> void {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            if (that.template holds<T>()) {
                func(std::forward<Self>(that).template extract<index_of_v<T, Ts...>>());
            }
        }

        // Unlike the single-closure form above, this one's return type IS
        // computed from the closure (std::invoke_result_t), so it's the
        // if_let() analogue of match()'s sharp edge, and was confirmed to
        // hit it identically before this was unified: a mutating
        // `[](auto& p) { p.x = 1; ... }` passed as then_fn used to fail to
        // compile even when called on a mutable Variant, for the same
        // reason match() did.
        template <typename T, typename Self, typename ThenFn, typename ElseFn>
        fn if_let(this Self&& that, ThenFn&& then_fn, ElseFn&& else_fn) noexcept(
            std::is_nothrow_invocable_v<ThenFn&, SelfMatchArg<Self, T>> &&
            std::is_nothrow_invocable_v<ElseFn&>)
            -> std::invoke_result_t<ThenFn&, SelfMatchArg<Self, T>> {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            static_assert(std::is_same_v<std::invoke_result_t<ThenFn&, SelfMatchArg<Self, T>>,
                                         std::invoke_result_t<ElseFn&>>,
                          "if_let()'s then_fn and else_fn must return the same type");
            if (that.template holds<T>()) {
                return then_fn(std::forward<Self>(that).template extract<index_of_v<T, Ts...>>());
            }
            return else_fn();
        }

        private:
        // Establishes a safe, recognizable baseline before any payload
        // exists at all - matters specifically for the
        // std::in_place_type_t<T> constructor: a freshly
        // default-constructed Variant here has no live alternative yet,
        // and storage_ is otherwise indeterminate (a plain unsigned
        // char[] member, never initialized by this constructor). Without
        // marking it valueless up front, a throw during the construction
        // that follows (see construct<T> below) would leave storage_'s
        // indeterminate bytes to be misread as *some* alternative's tag
        // by sheer chance when this Variant's destructor eventually runs
        // - calling a destructor on memory that was never actually
        // constructed. When needs_valueless is false, this is a no-op
        // (there's no such state to mark, and none is needed - every
        // construct<T> call this Variant makes is required to be
        // nothrow), so the constructor stays exactly as cheap as before.
        Variant() noexcept {
            if constexpr (Layout::needs_valueless) {
                self->mark_valueless();
            }
        }

        // The niche field's bytes are read/written as a plain memcpy'd
        // integer rather than through a typed pointer: it may straddle
        // part of a *different* alternative's payload representation
        // depending on which one is active, so there's no single type
        // that's ever legitimately in-lifetime at that address.
        static fn read_bytes(const unsigned char* p, std::size_t width) -> std::uint64_t {
            let v = std::uint64_t{0};
            std::memcpy(&v, p, width);
            return v;
        }

        static fn write_bytes(unsigned char* p, std::size_t width, std::uint64_t v) -> void {
            std::memcpy(p, &v, width);
        }

        // How many non-donor alternatives precede index I in Ts... order -
        // used to hand out sentinel values in a stable, deterministic
        // sequence (the first non-donor alternative gets spare value 0,
        // the second gets spare value 1, and so on).
        template <std::size_t I> static constexpr fn non_donor_rank() -> std::size_t {
            let count = std::size_t{0};
            for (let j = std::size_t{0}; j < I; ++j) {
                if (j != Layout::donor) {
                    ++count;
                }
            }
            return count;
        }

        template <std::size_t I> static constexpr fn non_donor_sentinel() -> std::uint64_t {
            constexpr let niche = Niche<typename Layout::Donor>::range;
            return nth_spare_value(niche, non_donor_rank<I>());
        }

        // Where alternative I's payload lives within storage_: always
        // offset 0 for the tagged layout (a real discriminant tells them
        // apart, so every alternative can start at the same place) and
        // for the donor itself (it *is* the niche-optimized layout's
        // baseline representation); for any other alternative under
        // niche-optimized storage, wherever fits_around_niche found room
        // for it. Uses StorageRepresentation throughout, not sizeof(T)/
        // alignof(T) directly, so a reference alternative is sized/
        // aligned as the pointer it's actually stored as.
        template <std::size_t I> static constexpr fn payload_offset() -> std::size_t {
            if constexpr (!is_niche_optimized || I == Layout::donor) {
                return 0;
            } else {
                using T = StorageRepresentation<std::tuple_element_t<I, std::tuple<Ts...>>>;
                constexpr let niche = Niche<typename Layout::Donor>::range;
                if constexpr (effective_payload_size<T> <= niche.offset) {
                    return 0;
                } else {
                    return align_up(niche.offset + niche.width, alignof(T));
                }
            }
        }

        // Address of storage_'s first byte, regardless of whether it's
        // actually a real byte buffer or the zero-size Unit placeholder
        // (see VariantLayout::all_payloads_empty) - every access into
        // storage_ goes through this, so which one it actually is never
        // leaks into a call site as a raw array-vs-not distinction. Safe
        // specifically because every offset ever added to this is
        // provably 0 whenever storage_ is actually Unit: that only
        // happens when every alternative is empty, which forces
        // niche_optimizable false (an empty alternative can never donate
        // a niche to derive a nonzero payload_offset from) except for the
        // single-alternative, no-valueless-needed case, where
        // payload_offset<I>() returns 0 unconditionally anyway - see
        // payload_offset's own comment.
        template <typename Self> fn storage_bytes(this Self&& that) -> decltype(auto) {
            constexpr let is_const_self = std::is_const_v<std::remove_reference_t<Self>>;
            using Byte = std::conditional_t<is_const_self, const unsigned char, unsigned char>;
            return reinterpret_cast<Byte*>(&that.storage_);
        }

        // Extracts a reference to alternative I's payload, laundering
        // through the same reinterpret_cast (and double-pointer-dereference
        // for a reference alternative, recovering the referent from the
        // pointer it's actually stored as) that get<T>() used to do
        // inline - shared by match()/if_let() now that get<T>() itself is
        // gone. Only ever called after holds<T>()/the active index is
        // already confirmed to match I.
        //
        // A single deducing-this template rather than the old &/const&
        // pair: Self carries the caller's exact constness, and
        // decltype(auto) is deduced solely from THIS instantiation's own
        // return statement - there's no sibling overload whose return type
        // the compiler also has to work out just to rank candidates (see
        // match()'s own comment for why that mattered). Value category
        // (lvalue vs rvalue) doesn't affect which branch runs here -
        // reading out of the byte buffer is always an lvalue access
        // regardless of Self's own rvalue-ness; extract<I>() below is
        // where a genuine move happens.
        template <std::size_t I, typename Self> fn payload_ref(this Self&& that) -> decltype(auto) {
            using T = std::tuple_element_t<I, std::tuple<Ts...>>;
            constexpr let offset = payload_offset<I>();
            constexpr let is_const_self = std::is_const_v<std::remove_reference_t<Self>>;
            if constexpr (std::is_reference_v<T>) {
                using Referent = std::remove_reference_t<T>;
                using Ptr = std::conditional_t<is_const_self, Referent* const*, Referent**>;
                return **std::launder(reinterpret_cast<Ptr>(that.storage_bytes() + offset));
            } else {
                using Ptr = std::conditional_t<is_const_self, const T*, T*>;
                return *std::launder(reinterpret_cast<Ptr>(that.storage_bytes() + offset));
            }
        }

        // Wraps payload_ref<I>() with the same "move a plain value
        // alternative, but only when Self is a genuinely non-const rvalue,
        // and never a reference alternative" decision RvalueMatchArg<T>
        // encodes - shared by match_dispatch<I> and if_let<T>(), so both
        // go through one place for the move-or-not call. A const rvalue
        // (Self = const Variant&&, from std::move()ing a const Variant)
        // deliberately takes the non-moving branch, same as the old &&
        // overload's behavior of simply not being callable on a const
        // object at all - there was never a valid move-from-const path.
        template <std::size_t I, typename Self> fn extract(this Self&& that) -> decltype(auto) {
            using T = std::tuple_element_t<I, std::tuple<Ts...>>;
            constexpr let should_move = !std::is_lvalue_reference_v<Self> &&
                                        !std::is_const_v<std::remove_reference_t<Self>> &&
                                        !std::is_reference_v<T>;
            if constexpr (should_move) {
                return std::move(that.template payload_ref<I>());
            } else {
                return that.template payload_ref<I>();
            }
        }

        // Chunk width for match_dispatch_switch/rank_to_index_switch below
        // - mirrors mpark/variant's own chunking granularity for chaining
        // switches to cover an arbitrarily large alternative count with
        // no hard ceiling: each level is a genuine switch over its own
        // 32-wide slice of the index space (so the switch-lowering pass
        // can still choose jump-table/bit-test/tree per level), and a
        // value that misses every case in the current level falls to
        // that level's default:, which recurses into the next 32-wide
        // slice - Base, Base+32, Base+64, ... - instead of degrading to a
        // linear chain the moment sizeof...(Ts) crosses some fixed cap.
        static constexpr let dispatch_switch_chunk = std::size_t{32};

        // Real switch statement over the already-resolved active index,
        // chunked in slices of dispatch_switch_chunk - confirmed via
        // actual -O2 x86_64 disassembly (not just reasoned about) that a
        // genuine switch construct is what lets GCC choose a jump table
        // for dense, large-enough alternative counts: a chain of
        // recursively-instantiated single-value `if`s, even after full
        // inlining, never gets recognized by the switch-lowering pass,
        // because there's no genuine switch construct left for it to act
        // on by the time that pass runs - only a literal `switch` in the
        // source does. Each case still calls ovl(extract<I>()) directly
        // inline (not through a function pointer): an earlier function-
        // pointer-vtable prototype was measured to compile down to a real
        // indirect *call* into a separate, non-inlined function per
        // alternative - matching mpark/variant's own documented reason
        // for moving away from that approach (in their case-cited 3x
        // regression) - whereas this keeps every branch's body visible
        // for inlining at the call site, exactly like libstdc++'s own
        // <=11-alternative std::visit fast path.
        //
        // Every case clamps its tuple_element_t index to a valid slot
        // (Base+I < N ? Base+I : 0) so cases beyond this Variant's own
        // alternative count stay well-formed to instantiate regardless of
        // N - discarded at runtime via the if constexpr guard, never
        // actually reachable there.
        template <std::size_t Base, typename Self, typename Ovl>
        fn match_dispatch_switch(this Self&& that, Ovl& ovl, std::size_t active) -> decltype(auto) {
            constexpr let n = sizeof...(Ts);
#define NICHES_MATCH_CASE(I)                                                                       \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            using T = std::tuple_element_t<(Base + (I) < n ? Base + (I) : 0), std::tuple<Ts...>>;  \
            static_assert(std::is_invocable_v<Ovl&, SelfMatchArg<Self, T>>,                        \
                          "match() has no closure whose overload matches this alternative");       \
            return ovl(                                                                            \
                std::forward<Self>(that).template extract<(Base + (I) < n ? Base + (I) : 0)>());   \
        } else {                                                                                   \
            __builtin_unreachable();                                                               \
        }
            switch (active) {
                NICHES_MATCH_CASE(0)
                NICHES_MATCH_CASE(1)
                NICHES_MATCH_CASE(2)
                NICHES_MATCH_CASE(3)
                NICHES_MATCH_CASE(4)
                NICHES_MATCH_CASE(5)
                NICHES_MATCH_CASE(6)
                NICHES_MATCH_CASE(7)
                NICHES_MATCH_CASE(8)
                NICHES_MATCH_CASE(9)
                NICHES_MATCH_CASE(10)
                NICHES_MATCH_CASE(11)
                NICHES_MATCH_CASE(12)
                NICHES_MATCH_CASE(13)
                NICHES_MATCH_CASE(14)
                NICHES_MATCH_CASE(15)
                NICHES_MATCH_CASE(16)
                NICHES_MATCH_CASE(17)
                NICHES_MATCH_CASE(18)
                NICHES_MATCH_CASE(19)
                NICHES_MATCH_CASE(20)
                NICHES_MATCH_CASE(21)
                NICHES_MATCH_CASE(22)
                NICHES_MATCH_CASE(23)
                NICHES_MATCH_CASE(24)
                NICHES_MATCH_CASE(25)
                NICHES_MATCH_CASE(26)
                NICHES_MATCH_CASE(27)
                NICHES_MATCH_CASE(28)
                NICHES_MATCH_CASE(29)
                NICHES_MATCH_CASE(30)
                NICHES_MATCH_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    return std::forward<Self>(that)
                        .template match_dispatch_switch<Base + dispatch_switch_chunk>(ovl, active);
                } else {
                    __builtin_unreachable();
                }
            }
#undef NICHES_MATCH_CASE
        }

        // Marks alternative I as the active one, without touching any
        // payload bytes - shared by both construct<T> overloads below,
        // called once per construction regardless of which one runs.
        template <std::size_t I> fn mark_active() noexcept -> void {
            if constexpr (!is_niche_optimized) {
                self->index_ = static_cast<Discriminant>(I);
            } else if constexpr (I != Layout::donor) {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                self->write_bytes(self->storage_bytes() + niche.offset, niche.width,
                                  self->non_donor_sentinel<I>());
            }
        }

        // Marks this Variant as holding no live alternative at all - the
        // one extra state Layout::needs_valueless reserves, one past
        // every real alternative's own tag/sentinel (rank
        // sizeof...(Ts) - 1, which no alternative ever claims - see
        // non_donor_rank/mark_active above). Only ever called when
        // needs_valueless is true - niche_optimizable/Discriminant's own
        // width only actually reserve room for this value in that case.
        fn mark_valueless() noexcept -> void {
            if constexpr (!is_niche_optimized) {
                self->index_ = static_cast<Discriminant>(sizeof...(Ts));
            } else {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                self->write_bytes(self->storage_bytes() + niche.offset, niche.width,
                                  nth_spare_value(niche, sizeof...(Ts) - 1));
            }
        }

        // T(Args...) might throw partway through, so this either has to
        // guarantee it can't (Tier A below, taken whenever that's
        // provably true), or make sure a throw can never leave *self
        // pointing at a "live" alternative that was never actually
        // constructed - the bug this whole mechanism exists to close
        // (confirmed, before this existed, via a real double-free under
        // ASan: mark the tag active, then let placement-new throw, then
        // let the destructor run ~T() on memory that was never
        // constructed).
        //
        // Three tiers, not two - the middle one matters in practice far
        // more than it might look: is_nothrow_constructible_v is often
        // false for perfectly safe, ordinary types simply because their
        // author didn't bother writing `noexcept` on a hand-written
        // constructor whose body obviously can't throw (e.g.
        // `Point(int x, int y) : x(x), y(y) {}`) - confirmed hitting
        // this for real against this project's own existing test suite.
        // Rejecting all of those at compile time (tier C's static_assert)
        // would make the safety net far more annoying than it's worth.
        //
        //  - Tier A (T(Args...) provably nothrow): direct construction,
        //    no temporary, exactly the original zero-overhead design.
        //  - Tier B (T(Args...) might throw, but T's own move
        //    constructor is provably nothrow): build T on the stack
        //    first - a throw there can't touch this Variant's storage_
        //    at all (this also sidesteps a subtlety specific to the
        //    donor alternative, whose own bytes double as the niche
        //    field: constructing it in place could leave a genuinely
        //    indeterminate pattern there if its constructor threw
        //    partway through) - then move it into storage, which is
        //    guaranteed not to throw, so there's no remaining risk
        //    window to protect and no valueless marking needed at all,
        //    regardless of whether this Variant reserves that state.
        //  - Tier C (both might throw): same as Tier B, but self is
        //    marked valueless immediately before the move into storage,
        //    since that move is the one remaining thing that could
        //    throw - if it does, self stays valueless rather than
        //    pointing at a half-constructed object, exactly mirroring
        //    std::variant's own documented behavior for that same worst
        //    case. Reaching this tier at all implies T's move isn't
        //    nothrow, which by definition (needs_valueless_v) already
        //    means this Variant reserved the state being relied on here
        //    - the static_assert is a sanity check, not a real
        //    constraint ordinary callers can trip.
        template <typename T, typename... Args>
            requires(!std::is_reference_v<T>)
        fn construct(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) -> void {
            constexpr let i = index_of_v<T, Ts...>;
            constexpr let offset = payload_offset<i>();
            if constexpr (std::is_nothrow_constructible_v<T, Args...>) {
                self->mark_active<i>();
                ::new (static_cast<void*>(self->storage_bytes() + offset))
                    T(std::forward<Args>(args)...);
            } else if constexpr (std::is_nothrow_move_constructible_v<T>) {
                T tmp(std::forward<Args>(args)...);
                self->mark_active<i>();
                ::new (static_cast<void*>(self->storage_bytes() + offset)) T(std::move(tmp));
            } else {
                static_assert(
                    Layout::needs_valueless,
                    "T(Args...) can throw and T's own move constructor isn't nothrow either, but "
                    "this Variant has no valueless-state safety net - this should be unreachable, "
                    "since needs_valueless_v is defined to be true whenever any alternative's move "
                    "constructor isn't nothrow.");
                T tmp(std::forward<Args>(args)...);
                self->mark_valueless();
                ::new (static_cast<void*>(self->storage_bytes() + offset)) T(std::move(tmp));
                self->mark_active<i>();
            }
        }

        // Stores a pointer to the referent instead of placement-newing T -
        // references aren't objects, so there's nothing to placement-new
        // or, later, destroy. Referent* is an ordinary object type
        // (pointers are objects even though references aren't), so
        // placement-new works normally on it. Takes T literally, same
        // reasoning as the create() overload above.
        template <typename T>
            requires std::is_reference_v<T>
        fn construct(T referent) noexcept -> void {
            using Referent = std::remove_reference_t<T>;
            constexpr let i = index_of_v<T, Ts...>;
            self->mark_active<i>();
            constexpr let offset = payload_offset<i>();
            Referent* ptr = &referent;
            ::new (static_cast<void*>(self->storage_bytes() + offset)) Referent*(ptr);
        }

        // Which alternative is active right now. For the tagged layout
        // this is just the stored field; for niche-optimized storage it's
        // read back out of the donor's niche bytes - a pattern inside the
        // donor's own valid range means the donor is active, and any
        // other specific reserved pattern identifies exactly one other
        // alternative. A single alternative is unconditionally active - no
        // bytes to read at all, and Niche<Layout::Donor>::range wouldn't
        // even exist as a member if that alternative has no niche of its
        // own (e.g. Variant<int>), so this must short-circuit before ever
        // naming it.
        fn active_index() const noexcept -> std::size_t {
            if constexpr (!is_niche_optimized) {
                if constexpr (Layout::needs_valueless) {
                    if (self->index_ == static_cast<Discriminant>(sizeof...(Ts))) {
                        return variant_npos;
                    }
                }
                return static_cast<std::size_t>(self->index_);
            } else if constexpr (sizeof...(Ts) == 1 && !Layout::needs_valueless) {
                return 0;
            } else {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                let tag = read_bytes(self->storage_bytes() + niche.offset, niche.width);
                if constexpr (sizeof...(Ts) == 1) {
                    // needs_valueless is true here (the branch above
                    // already ruled out the alternative) - the donor's
                    // own valid range means it's active, and the sole
                    // reserved spare pattern (rank 0, nothing else
                    // claims it when there are no non-donor
                    // alternatives at all) means valueless.
                    return value_in_range(tag, niche.valid_start, niche.valid_end) ? 0
                                                                                   : variant_npos;
                } else {
                    if (value_in_range(tag, niche.valid_start, niche.valid_end)) {
                        return Layout::donor;
                    }
                    // non_donor_sentinel<I>() hands out tags as a dense,
                    // contiguous run - (niche.valid_end + 1 +
                    // non_donor_rank<I>()) mod total - starting right
                    // after the donor's own valid range (see
                    // nth_spare_value in range.hpp). That means the rank
                    // a given tag corresponds to is recoverable by
                    // subtracting the run's start and masking to the
                    // run's width (total is always a power of two, or 0
                    // meaning "the donor's own range is the only thing
                    // excluded, so every remaining uint64_t value is
                    // fair game and natural 64-bit wraparound already is
                    // mod 2^64") - one subtraction and one AND, rather
                    // than walking every alternative's sentinel one
                    // equality test at a time. niche/total/mask stay
                    // local `constexpr let`s (not a helper's own
                    // parameter) so this arithmetic is guaranteed to fold
                    // at compile time rather than merely hoping the
                    // compiler inlines it.
                    constexpr let total = total_patterns(niche.width);
                    constexpr let mask = total == 0 ? ~std::uint64_t{0} : total - 1;
                    let rank = (tag - niche.valid_end - 1) & mask;
                    if constexpr (Layout::needs_valueless) {
                        if (rank == sizeof...(Ts) - 1) {
                            return variant_npos;
                        }
                    }
                    return self->rank_to_index_switch<0>(rank);
                }
            }
        }

        // rank -> real Ts... index, precomputed once at compile time:
        // rank 0 is the first alternative that isn't the donor, rank 1 is
        // the second, and so on (skipping the donor's own slot, which
        // never gets a sentinel of its own).
        static constexpr fn build_rank_table() -> std::array<std::size_t, sizeof...(Ts)> {
            std::array<std::size_t, sizeof...(Ts)> table{};
            std::size_t rank = 0;
            for (std::size_t i = 0; i < sizeof...(Ts); ++i) {
                if (i != Layout::donor) {
                    table[rank] = i;
                    ++rank;
                }
            }
            return table;
        }

        // Resolves rank -> real index via a genuine switch whose case
        // bodies return build_rank_table()[I] for literal I - a value
        // that's folded to a compile-time constant at each case, not
        // loaded from the table at runtime. That distinction matters: an
        // earlier prototype that did a runtime `rank_table[rank]` array
        // load added a real, measured extra indirection for the common
        // case of a Variant with only one non-donor alternative (e.g.
        // Option<T>) - confirmed via -O2 disassembly - where there's
        // nothing to actually disambiguate. Switching to compile-time-
        // folded literals per case lets the compiler collapse that trivial
        // case down to a single unconditional return (no table load at
        // all), while still leaving it free to synthesize a jump table
        // once rank's range is dense and large enough to be worth it -
        // confirmed, also via disassembly, to fuse into the exact same
        // single jump table as match_dispatch_switch above for an 8-
        // alternative Variant, going directly from rank to the correct
        // payload computation with no intermediate materialized index at
        // all.
        template <std::size_t Base>
        fn rank_to_index_switch(std::uint64_t rank) const noexcept -> std::size_t {
            constexpr let rank_table = build_rank_table();
            constexpr let rank_count = sizeof...(Ts) - 1;
#define NICHES_RANK_CASE(I)                                                                        \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < rank_count) {                                                 \
            return rank_table[Base + (I) < rank_count ? Base + (I) : 0];                           \
        } else {                                                                                   \
            __builtin_unreachable();                                                               \
        }
            switch (rank) {
                NICHES_RANK_CASE(0)
                NICHES_RANK_CASE(1)
                NICHES_RANK_CASE(2)
                NICHES_RANK_CASE(3)
                NICHES_RANK_CASE(4)
                NICHES_RANK_CASE(5)
                NICHES_RANK_CASE(6)
                NICHES_RANK_CASE(7)
                NICHES_RANK_CASE(8)
                NICHES_RANK_CASE(9)
                NICHES_RANK_CASE(10)
                NICHES_RANK_CASE(11)
                NICHES_RANK_CASE(12)
                NICHES_RANK_CASE(13)
                NICHES_RANK_CASE(14)
                NICHES_RANK_CASE(15)
                NICHES_RANK_CASE(16)
                NICHES_RANK_CASE(17)
                NICHES_RANK_CASE(18)
                NICHES_RANK_CASE(19)
                NICHES_RANK_CASE(20)
                NICHES_RANK_CASE(21)
                NICHES_RANK_CASE(22)
                NICHES_RANK_CASE(23)
                NICHES_RANK_CASE(24)
                NICHES_RANK_CASE(25)
                NICHES_RANK_CASE(26)
                NICHES_RANK_CASE(27)
                NICHES_RANK_CASE(28)
                NICHES_RANK_CASE(29)
                NICHES_RANK_CASE(30)
                NICHES_RANK_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < rank_count) {
                    return rank_to_index_switch<Base + dispatch_switch_chunk>(rank);
                } else {
                    __builtin_unreachable();
                }
            }
#undef NICHES_RANK_CASE
        }

        // If other is itself valueless, self becomes valueless too rather
        // than falling into move_construct_at's switch with an index no
        // real alternative ever has - matches std::variant's own
        // documented behavior for moving from a valueless source.
        //
        // NOT unconditionally noexcept: construct<T>'s Tier C path
        // (see its own comment) can genuinely throw whenever
        // Layout::needs_valueless is true, and a throw escaping a
        // function actually marked noexcept calls std::terminate()
        // immediately - bypassing any caller's try/catch entirely,
        // regardless of this class's own valueless-state bookkeeping.
        // Confirmed the hard way: an earlier version of this function
        // (and move_construct_at below) was marked plain noexcept,
        // and a genuine Tier C throw during move-assignment terminated
        // the process instead of being caught, despite the Variant
        // itself already being safely valueless by that point.
        fn move_construct_from(Variant& other) noexcept((std::is_nothrow_move_constructible_v<Ts> &&
                                                         ...)) -> void {
            let other_active = other.active_index();
            if constexpr (Layout::needs_valueless) {
                if (other_active == variant_npos) {
                    self->mark_valueless();
                    return;
                }
            }
            self->move_construct_at<0>(other, other_active);
        }

        // Routes through construct<T> rather than placement-newing
        // directly (as this used to, before construct<T> took Args...
        // instead of a single by-value T): a forwarding-reference
        // parameter has no intermediate by-value temporary the way the
        // old single-T-by-value construct<T> did, so this doesn't
        // reintroduce the spurious extra move+destroy bug that originally
        // motivated splitting mark_active out on its own - verified via a
        // destructor-counting regression test before relying on it.
        //
        // Chunked the same way as match_dispatch_switch/
        // rank_to_index_switch above and for the same reason: this runs
        // on every move-construction of a niche-optimized or tagged
        // Variant, and a genuine switch (confirmed via -O2 disassembly)
        // lets the compiler choose jump-table/bit-test/tree lowering per
        // chunk instead of an always-linear chain of recursively-
        // instantiated single-value `if`s.
        template <std::size_t Base>
        fn move_construct_at(Variant& other, std::size_t active) noexcept(
            (std::is_nothrow_move_constructible_v<Ts> && ...)) -> void {
            constexpr let n = sizeof...(Ts);
#define NICHES_MOVE_CASE(I)                                                                        \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            using T = std::tuple_element_t<idx, std::tuple<Ts...>>;                                \
            constexpr let offset = payload_offset<idx>();                                          \
            if constexpr (std::is_reference_v<T>) {                                                \
                using Referent = std::remove_reference_t<T>;                                       \
                Referent* ptr =                                                                    \
                    *std::launder(reinterpret_cast<Referent**>(other.storage_bytes() + offset));   \
                self->construct<T>(static_cast<T>(*ptr));                                          \
            } else {                                                                               \
                self->construct<T>(std::move(                                                      \
                    *std::launder(reinterpret_cast<T*>(other.storage_bytes() + offset))));         \
            }                                                                                      \
            return;                                                                                \
        } else {                                                                                   \
            return;                                                                                \
        }
            switch (active) {
                NICHES_MOVE_CASE(0)
                NICHES_MOVE_CASE(1)
                NICHES_MOVE_CASE(2)
                NICHES_MOVE_CASE(3)
                NICHES_MOVE_CASE(4)
                NICHES_MOVE_CASE(5)
                NICHES_MOVE_CASE(6)
                NICHES_MOVE_CASE(7)
                NICHES_MOVE_CASE(8)
                NICHES_MOVE_CASE(9)
                NICHES_MOVE_CASE(10)
                NICHES_MOVE_CASE(11)
                NICHES_MOVE_CASE(12)
                NICHES_MOVE_CASE(13)
                NICHES_MOVE_CASE(14)
                NICHES_MOVE_CASE(15)
                NICHES_MOVE_CASE(16)
                NICHES_MOVE_CASE(17)
                NICHES_MOVE_CASE(18)
                NICHES_MOVE_CASE(19)
                NICHES_MOVE_CASE(20)
                NICHES_MOVE_CASE(21)
                NICHES_MOVE_CASE(22)
                NICHES_MOVE_CASE(23)
                NICHES_MOVE_CASE(24)
                NICHES_MOVE_CASE(25)
                NICHES_MOVE_CASE(26)
                NICHES_MOVE_CASE(27)
                NICHES_MOVE_CASE(28)
                NICHES_MOVE_CASE(29)
                NICHES_MOVE_CASE(30)
                NICHES_MOVE_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    self->move_construct_at<Base + dispatch_switch_chunk>(other, active);
                }
            }
#undef NICHES_MOVE_CASE
        }

        // Mirrors move_construct_from/move_construct_at exactly, copying
        // instead of moving - only ever instantiated for a Variant whose
        // Ts... are all copy-constructible (see the copy constructor/
        // assignment operator's requires clause), so this never needs to
        // compile, let alone run, for a move-only alternative.
        fn copy_construct_from(const Variant& other) noexcept(
            (std::is_nothrow_copy_constructible_v<Ts> && ...)) -> void {
            let other_active = other.active_index();
            if constexpr (Layout::needs_valueless) {
                if (other_active == variant_npos) {
                    self->mark_valueless();
                    return;
                }
            }
            self->copy_construct_at<0>(other, other_active);
        }

        template <std::size_t Base>
        fn copy_construct_at(const Variant& other, std::size_t active) noexcept(
            (std::is_nothrow_copy_constructible_v<Ts> && ...)) -> void {
            constexpr let n = sizeof...(Ts);
#define NICHES_COPY_CASE(I)                                                                        \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            using T = std::tuple_element_t<idx, std::tuple<Ts...>>;                                \
            constexpr let offset = payload_offset<idx>();                                          \
            if constexpr (std::is_reference_v<T>) {                                                \
                using Referent = std::remove_reference_t<T>;                                       \
                Referent* ptr = *std::launder(                                                     \
                    reinterpret_cast<Referent* const*>(other.storage_bytes() + offset));           \
                self->construct<T>(static_cast<T>(*ptr));                                          \
            } else {                                                                               \
                self->construct<T>(                                                                \
                    *std::launder(reinterpret_cast<const T*>(other.storage_bytes() + offset)));    \
            }                                                                                      \
            return;                                                                                \
        } else {                                                                                   \
            return;                                                                                \
        }
            switch (active) {
                NICHES_COPY_CASE(0)
                NICHES_COPY_CASE(1)
                NICHES_COPY_CASE(2)
                NICHES_COPY_CASE(3)
                NICHES_COPY_CASE(4)
                NICHES_COPY_CASE(5)
                NICHES_COPY_CASE(6)
                NICHES_COPY_CASE(7)
                NICHES_COPY_CASE(8)
                NICHES_COPY_CASE(9)
                NICHES_COPY_CASE(10)
                NICHES_COPY_CASE(11)
                NICHES_COPY_CASE(12)
                NICHES_COPY_CASE(13)
                NICHES_COPY_CASE(14)
                NICHES_COPY_CASE(15)
                NICHES_COPY_CASE(16)
                NICHES_COPY_CASE(17)
                NICHES_COPY_CASE(18)
                NICHES_COPY_CASE(19)
                NICHES_COPY_CASE(20)
                NICHES_COPY_CASE(21)
                NICHES_COPY_CASE(22)
                NICHES_COPY_CASE(23)
                NICHES_COPY_CASE(24)
                NICHES_COPY_CASE(25)
                NICHES_COPY_CASE(26)
                NICHES_COPY_CASE(27)
                NICHES_COPY_CASE(28)
                NICHES_COPY_CASE(29)
                NICHES_COPY_CASE(30)
                NICHES_COPY_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    self->copy_construct_at<Base + dispatch_switch_chunk>(other, active);
                }
            }
#undef NICHES_COPY_CASE
        }

        // Only ever called once self and other are already confirmed to
        // hold the same alternative - payload_ref<idx>() already handles
        // a reference alternative uniformly (dereferencing to the
        // referent), so swapping "whichever object each side refers to"
        // isn't a separate case to write: it falls out of swapping
        // whatever payload_ref<idx>() itself hands back, exactly like
        // match()/if_let() already do.
        template <std::size_t Base>
        fn swap_same_index(Variant& other,
                           std::size_t active) noexcept((std::is_nothrow_swappable_v<Ts> && ...))
            -> void {
            constexpr let n = sizeof...(Ts);
#define NICHES_SWAP_CASE(I)                                                                        \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            using std::swap;                                                                       \
            swap(self->payload_ref<idx>(), other.payload_ref<idx>());                              \
            return;                                                                                \
        } else {                                                                                   \
            return;                                                                                \
        }
            switch (active) {
                NICHES_SWAP_CASE(0)
                NICHES_SWAP_CASE(1)
                NICHES_SWAP_CASE(2)
                NICHES_SWAP_CASE(3)
                NICHES_SWAP_CASE(4)
                NICHES_SWAP_CASE(5)
                NICHES_SWAP_CASE(6)
                NICHES_SWAP_CASE(7)
                NICHES_SWAP_CASE(8)
                NICHES_SWAP_CASE(9)
                NICHES_SWAP_CASE(10)
                NICHES_SWAP_CASE(11)
                NICHES_SWAP_CASE(12)
                NICHES_SWAP_CASE(13)
                NICHES_SWAP_CASE(14)
                NICHES_SWAP_CASE(15)
                NICHES_SWAP_CASE(16)
                NICHES_SWAP_CASE(17)
                NICHES_SWAP_CASE(18)
                NICHES_SWAP_CASE(19)
                NICHES_SWAP_CASE(20)
                NICHES_SWAP_CASE(21)
                NICHES_SWAP_CASE(22)
                NICHES_SWAP_CASE(23)
                NICHES_SWAP_CASE(24)
                NICHES_SWAP_CASE(25)
                NICHES_SWAP_CASE(26)
                NICHES_SWAP_CASE(27)
                NICHES_SWAP_CASE(28)
                NICHES_SWAP_CASE(29)
                NICHES_SWAP_CASE(30)
                NICHES_SWAP_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    self->swap_same_index<Base + dispatch_switch_chunk>(other, active);
                }
            }
#undef NICHES_SWAP_CASE
        }

        template <std::size_t Base>
        fn equals_at(const Variant& other, std::size_t active) const -> bool {
            constexpr let n = sizeof...(Ts);
#define NICHES_EQ_CASE(I)                                                                          \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            return self->payload_ref<idx>() == other.payload_ref<idx>();                           \
        } else {                                                                                   \
            return false;                                                                          \
        }
            switch (active) {
                NICHES_EQ_CASE(0)
                NICHES_EQ_CASE(1)
                NICHES_EQ_CASE(2)
                NICHES_EQ_CASE(3)
                NICHES_EQ_CASE(4)
                NICHES_EQ_CASE(5)
                NICHES_EQ_CASE(6)
                NICHES_EQ_CASE(7)
                NICHES_EQ_CASE(8)
                NICHES_EQ_CASE(9)
                NICHES_EQ_CASE(10)
                NICHES_EQ_CASE(11)
                NICHES_EQ_CASE(12)
                NICHES_EQ_CASE(13)
                NICHES_EQ_CASE(14)
                NICHES_EQ_CASE(15)
                NICHES_EQ_CASE(16)
                NICHES_EQ_CASE(17)
                NICHES_EQ_CASE(18)
                NICHES_EQ_CASE(19)
                NICHES_EQ_CASE(20)
                NICHES_EQ_CASE(21)
                NICHES_EQ_CASE(22)
                NICHES_EQ_CASE(23)
                NICHES_EQ_CASE(24)
                NICHES_EQ_CASE(25)
                NICHES_EQ_CASE(26)
                NICHES_EQ_CASE(27)
                NICHES_EQ_CASE(28)
                NICHES_EQ_CASE(29)
                NICHES_EQ_CASE(30)
                NICHES_EQ_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    return self->equals_at<Base + dispatch_switch_chunk>(other, active);
                }
                return false;
            }
#undef NICHES_EQ_CASE
        }

        fn destroy() noexcept -> void {
            self->destroy_at<0>(self->active_index());
        }

        // A reference alternative has nothing to destroy - references
        // have no destructor, and the pointer bytes stored for one don't
        // own the referent. Chunked the same way as move_construct_at
        // above - this runs on every destruction of a niche-optimized or
        // tagged Variant.
        template <std::size_t Base> fn destroy_at(std::size_t active) noexcept -> void {
            constexpr let n = sizeof...(Ts);
#define NICHES_DESTROY_CASE(I)                                                                     \
    case (Base + (I)):                                                                             \
        if constexpr ((Base + (I)) < n) {                                                          \
            constexpr let idx = Base + (I) < n ? Base + (I) : 0;                                   \
            using T = std::tuple_element_t<idx, std::tuple<Ts...>>;                                \
            if constexpr (!std::is_reference_v<T>) {                                               \
                std::launder(reinterpret_cast<T*>(self->storage_bytes() + payload_offset<idx>()))  \
                    ->~T();                                                                        \
            }                                                                                      \
            return;                                                                                \
        } else {                                                                                   \
            return;                                                                                \
        }
            switch (active) {
                NICHES_DESTROY_CASE(0)
                NICHES_DESTROY_CASE(1)
                NICHES_DESTROY_CASE(2)
                NICHES_DESTROY_CASE(3)
                NICHES_DESTROY_CASE(4)
                NICHES_DESTROY_CASE(5)
                NICHES_DESTROY_CASE(6)
                NICHES_DESTROY_CASE(7)
                NICHES_DESTROY_CASE(8)
                NICHES_DESTROY_CASE(9)
                NICHES_DESTROY_CASE(10)
                NICHES_DESTROY_CASE(11)
                NICHES_DESTROY_CASE(12)
                NICHES_DESTROY_CASE(13)
                NICHES_DESTROY_CASE(14)
                NICHES_DESTROY_CASE(15)
                NICHES_DESTROY_CASE(16)
                NICHES_DESTROY_CASE(17)
                NICHES_DESTROY_CASE(18)
                NICHES_DESTROY_CASE(19)
                NICHES_DESTROY_CASE(20)
                NICHES_DESTROY_CASE(21)
                NICHES_DESTROY_CASE(22)
                NICHES_DESTROY_CASE(23)
                NICHES_DESTROY_CASE(24)
                NICHES_DESTROY_CASE(25)
                NICHES_DESTROY_CASE(26)
                NICHES_DESTROY_CASE(27)
                NICHES_DESTROY_CASE(28)
                NICHES_DESTROY_CASE(29)
                NICHES_DESTROY_CASE(30)
                NICHES_DESTROY_CASE(31)
            default:
                if constexpr (Base + dispatch_switch_chunk < n) {
                    self->destroy_at<Base + dispatch_switch_chunk>(active);
                }
            }
#undef NICHES_DESTROY_CASE
        }

        static constexpr let storage_size = std::max({sizeof(StorageRepresentation<Ts>)...});
        static constexpr let storage_align = std::max({alignof(StorageRepresentation<Ts>)...});
        using DiscriminantStorage = std::conditional_t<is_niche_optimized, Unit, Discriminant>;

        // Collapses to the zero-size Unit placeholder - same trick as
        // DiscriminantStorage above - whenever every alternative is empty
        // (Layout::all_payloads_empty): nothing is ever actually
        // placement-new'd into real bytes there (an empty type's
        // constructor/destructor write nothing), so reserving
        // storage_size real bytes for it would only ever be dead weight.
        // Every access into storage_ goes through storage_bytes() above,
        // which is agnostic to which of the two this actually is.
        using StorageBuffer =
            std::conditional_t<Layout::all_payloads_empty, Unit, unsigned char[storage_size]>;

        [[no_unique_address]] DiscriminantStorage index_;
        [[no_unique_address]] alignas(storage_align) StorageBuffer storage_;
    };

    // Variant<Ts...>'s own niche. Three cases, the first two ultimately
    // expressed as "some spare patterns beyond a valid range in a
    // specific field":
    //
    //  - Niche-optimized storage has no separate tag; the field IS the
    //    donor's own niche field, and everything Variant<Ts...> itself
    //    considers "valid" is the donor's own valid range plus however
    //    many sentinel patterns construct<T>/mark_valueless hand out
    //    (the first sizeof...(Ts) - 1 spare values for the non-donor
    //    alternatives, plus one more when Layout::needs_valueless, by
    //    construction) - so from an outer consumer's perspective, the new
    //    valid_end is simply the last such pattern actually consumed.
    //    Whatever's left beyond that remains a real niche, enabling
    //    further nesting exactly like any other leaf niche.
    //  - A single alternative with no niche of its own (e.g.
    //    Variant<int>) is also niche_optimizable (nothing to
    //    discriminate), but there's no donor niche to derive a range
    //    from and nothing to offer an outer consumer either - the
    //    all-zero Range sentinel, same as "not found" elsewhere in this
    //    library.
    //  - Otherwise, it's the shrunk discriminant's own spare capacity, as
    //    established when Discriminant was first shrunk.
    template <typename... Ts> struct Niche<Variant<Ts...>> {
        using V = Variant<Ts...>;
        using Layout = VariantLayout<Ts...>;

        static constexpr let range = [] {
            if constexpr (Layout::niche_optimizable) {
                if constexpr (Niche<typename Layout::Donor>::has_niche) {
                    constexpr let donor_niche = Niche<typename Layout::Donor>::range;
                    constexpr let consumed = sizeof...(Ts) - 1 + Layout::extra_states;
                    constexpr let new_valid_end = consumed == 0
                                                      ? donor_niche.valid_end
                                                      : nth_spare_value(donor_niche, consumed - 1);
                    return Range(donor_niche.offset, donor_niche.width, donor_niche.valid_start,
                                 new_valid_end);
                } else {
                    return Range(0, 0, 0, 0);
                }
            } else {
                return Range(V::discriminant_offset(), sizeof(typename V::Discriminant), 0,
                             sizeof...(Ts) - 1 + Layout::extra_states);
            }
        }();
        static constexpr let has_niche = available(range) > 0;
    };

    // ADL-found free function, for unqualified `swap(a, b)` and
    // std::swap-via-ADL callers - mirrors std::variant's own free swap.
    template <typename... Ts>
    fn swap(Variant<Ts...>& a, Variant<Ts...>& b) noexcept(noexcept(a.swap(b))) -> void {
        a.swap(b);
    }

    // A genuinely free function template, unlike ==/!= above - deliberately
    // mirroring libstdc++'s own std::variant<Ts...>::operator<=>, which is
    // a free function for exactly this reason (confirmed by reading its
    // actual source): std::compare_three_way_result_t<Ts> is ill-formed
    // whenever some Ts doesn't support <=>, and a *member* function's
    // return type is checked the moment Variant<Ts...> itself is
    // instantiated, regardless of whether operator<=> is ever called - a
    // requires clause only gates overload resolution, it doesn't defer
    // that check (confirmed empirically: wrapping it in a dummy member
    // template parameter does NOT help, since the return type still only
    // depends on the *class's* Ts..., already fixed by the time the class
    // is instantiated, not on the dummy parameter). A free function
    // template's own Ts... are deduced fresh at each call, so its return
    // type is only ever evaluated once overload resolution has already
    // confirmed the requires clause holds for this specific
    // instantiation. compare_at is exposed as a public method on Variant
    // for this to call into (private access isn't available to a
    // non-member, non-friend function).
    template <typename... Ts>
        requires(requires(const Ts& a, const Ts& b) { a <=> b; } && ...)
    fn operator<=>(const Variant<Ts...>& lhs, const Variant<Ts...>& rhs)
        ->std::common_comparison_category_t<std::compare_three_way_result_t<Ts>...> {
        using Ordering = std::common_comparison_category_t<std::compare_three_way_result_t<Ts>...>;
        if constexpr (VariantLayout<Ts...>::needs_valueless) {
            let lhs_valueless = lhs.valueless_by_exception();
            let rhs_valueless = rhs.valueless_by_exception();
            if (lhs_valueless || rhs_valueless) {
                if (lhs_valueless && rhs_valueless) {
                    return Ordering(std::strong_ordering::equal);
                }
                return lhs_valueless ? Ordering(std::strong_ordering::less)
                                     : Ordering(std::strong_ordering::greater);
            }
        }
        if (let c = lhs.index() <=> rhs.index(); c != 0) {
            return Ordering(c);
        }
        return lhs.template compare_at<0, Ordering>(rhs, lhs.index());
    }
} // namespace niches

// Combines index()'s hash with the active value's own std::hash,
// boost::hash_combine-style - the same "hash the underlying value"
// idea a scoped enum's hash already reduces to, extended with the
// index the way std::hash<std::variant<Ts...>> itself is specified
// to work. A valueless Variant hashes as just the index term (no
// value to fold in) - unspecified precisely what that collides with
// is fine, the same way std::variant leaves its own valueless hash
// otherwise unconstrained beyond being consistent. Specialized via a
// qualified name (std::hash<...>) rather than reopening namespace std,
// per the standard's own allowance for a template specialization's own
// enclosing-namespace declaration to be elided when it's unambiguous.
template <typename... Ts> struct std::hash<niches::Variant<Ts...>> {
    fn operator()(const niches::Variant<Ts...>& v) const->std::size_t {
        let seed = std::hash<std::size_t>{}(v.index());
        if constexpr (niches::VariantLayout<Ts...>::needs_valueless) {
            if (v.valueless_by_exception()) {
                return seed;
            }
        }
        let value_hash = v.match([](const auto& value) -> std::size_t {
            using T = std::remove_cvref_t<decltype(value)>;
            return std::hash<T>{}(value);
        });
        return seed ^ (value_hash + 0x9e3779b9U + (seed << 6) + (seed >> 2));
    }
};

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_VARIANT_H
