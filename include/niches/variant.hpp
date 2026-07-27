//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_VARIANT_H
#define NICHES_VARIANT_H
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
    // this library's public API is entirely type-based (create<T>/
    // holds<T>/get<T>()), so a duplicate type would permanently strand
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
        // unconditionally: it's the one case where niche_optimizable can
        // be true even though the donor has no niche of its own (e.g.
        // Variant<int> - int has no niche, but a single alternative is
        // unconditionally active, so there's nothing to discriminate
        // regardless). Every other branch here assumes reaching it means
        // Niche<Donor>::has_niche is true, and Niche<Donor>::range only
        // exists as a member when that's the case.
        static constexpr let niche_optimizable = [] {
            if constexpr (sizeof...(Ts) == 1) {
                return true;
            } else if constexpr (!Niche<Donor>::has_niche) {
                return false;
            } else {
                constexpr let niche = Niche<Donor>::range;
                return available(niche) >= sizeof...(Ts) - 1 && all_others_fit<0>(niche);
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
                                      : std::uint64_t{Count} <= (std::uint64_t{1} << 32)
                                          ? std::size_t{4}
                                          : std::size_t{8};
        return min_for_count > Align ? min_for_count : Align;
    }

    template <std::size_t Count, std::size_t Align>
    using DiscriminantType = std::conditional_t<
        (discriminant_width<Count, Align>() <= 1), std::uint8_t,
        std::conditional_t<(discriminant_width<Count, Align>() <= 2), std::uint16_t,
                           std::conditional_t<(discriminant_width<Count, Align>() <= 4),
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
        using Discriminant = DiscriminantType<sizeof...(Ts), Layout::storage_align>;
        static constexpr let is_niche_optimized = Layout::niche_optimizable;

        // Constructs T in place from Args..., forwarded directly into its
        // final storage - a strict superset of the old single-value-by-
        // copy shape: it still works for a plain value (Args... = {T}, or
        // a convertible single argument), but also supports genuine
        // in-place/multi-argument construction, with no intermediate
        // temporary. T(std::forward<Args>(args)...) is parenthesized
        // direct-initialization, which works uniformly for both
        // constructor-having types and plain aggregates only because of
        // C++20's parenthesized-aggregate-initialization - don't "fix"
        // this to brace-init, that silently changes narrowing and
        // evaluation-order behavior.
        //
        // noexcept covers both constructing T AND the implicit move of
        // the whole Variant out of this function via `return v;` - NRVO
        // is never guaranteed by the standard, so if the compiler doesn't
        // elide it, Variant's own move constructor genuinely runs and
        // could throw if some OTHER Ts... has a throwing move, even when
        // T itself constructs without throwing.
        template <typename T, typename... Args>
            requires(!std::is_reference_v<T>)
        static fn create(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...> &&
                                                  (std::is_nothrow_move_constructible_v<Ts> && ...))
            -> Variant {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            Variant v;
            v.template construct<T>(std::forward<Args>(args)...);
            return v;
        }

        // A reference-typed alternative can't be constructed the same
        // way - references aren't objects, so there's no T to placement-
        // new; this stores a pointer to the referent instead (see
        // construct() below). Takes T literally rather than a separately-
        // deduced forwarding reference: with a forwarding reference, the
        // deduced argument type is independent of the explicitly-given T,
        // so e.g. create<int&&>(some_named_lvalue) would silently deduce
        // around the mismatch and compile when it should be rejected.
        // Typing the parameter as the literal T closes that for free via
        // ordinary reference-binding rules - confirmed empirically during
        // development that both directions of mismatch (lvalue where T
        // requires &&, rvalue where T requires &) are correctly rejected
        // this way.
        template <typename T>
            requires std::is_reference_v<T>
        static fn create(T referent) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...))
            -> Variant {
            static_assert(is_alternative_v<T, Ts...>, "T is not an alternative of this Variant");
            Variant v;
            v.template construct<T>(std::forward<T>(referent));
            return v;
        }

        Variant(const Variant&) = delete;
        fn operator=(const Variant&)->Variant& = delete;

        Variant(Variant&& other) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...)) {
            self->move_construct_from(other);
        }

        fn operator=(Variant&& other) noexcept((std::is_nothrow_move_constructible_v<Ts> && ...))
            ->Variant& {
            if (self != &other) {
                self->destroy();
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
        Variant() noexcept = default;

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
                return **std::launder(reinterpret_cast<Ptr>(&that.storage_[offset]));
            } else {
                using Ptr = std::conditional_t<is_const_self, const T*, T*>;
                return *std::launder(reinterpret_cast<Ptr>(&that.storage_[offset]));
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
                self->write_bytes(&self->storage_[niche.offset], niche.width,
                                  self->template non_donor_sentinel<I>());
            }
        }

        template <typename T, typename... Args>
            requires(!std::is_reference_v<T>)
        fn construct(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) -> void {
            constexpr let i = index_of_v<T, Ts...>;
            self->template mark_active<i>();
            constexpr let offset = payload_offset<i>();
            ::new (static_cast<void*>(&self->storage_[offset])) T(std::forward<Args>(args)...);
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
            self->template mark_active<i>();
            constexpr let offset = payload_offset<i>();
            Referent* ptr = &referent;
            ::new (static_cast<void*>(&self->storage_[offset])) Referent*(ptr);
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
                return static_cast<std::size_t>(self->index_);
            } else if constexpr (sizeof...(Ts) == 1) {
                return 0;
            } else {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                let tag = read_bytes(&self->storage_[niche.offset], niche.width);
                if (value_in_range(tag, niche.valid_start, niche.valid_end)) {
                    return Layout::donor;
                }
                // non_donor_sentinel<I>() hands out tags as a dense,
                // contiguous run - (niche.valid_end + 1 +
                // non_donor_rank<I>()) mod total - starting right after
                // the donor's own valid range (see nth_spare_value in
                // range.hpp). That means the rank a given tag corresponds
                // to is recoverable by subtracting the run's start and
                // masking to the run's width (total is always a power of
                // two, or 0 meaning "the donor's own range is the only
                // thing excluded, so every remaining uint64_t value is
                // fair game and natural 64-bit wraparound already is mod
                // 2^64") - one subtraction and one AND, rather than
                // walking every alternative's sentinel one equality test
                // at a time. niche/total/mask stay local `constexpr
                // let`s (not a helper's own parameter) so this arithmetic
                // is guaranteed to fold at compile time rather than
                // merely hoping the compiler inlines it.
                constexpr let total = total_patterns(niche.width);
                constexpr let mask = total == 0 ? ~std::uint64_t{0} : (total - 1);
                let rank = (tag - niche.valid_end - 1) & mask;
                return self->template rank_to_index_switch<0>(rank);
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

        fn move_construct_from(Variant& other) noexcept -> void {
            self->template move_construct_at<0>(other, other.active_index());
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
        fn move_construct_at(Variant& other, std::size_t active) noexcept -> void {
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
                    *std::launder(reinterpret_cast<Referent**>(&other.storage_[offset]));          \
                self->template construct<T>(static_cast<T>(*ptr));                                 \
            } else {                                                                               \
                self->template construct<T>(                                                       \
                    std::move(*std::launder(reinterpret_cast<T*>(&other.storage_[offset]))));      \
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
                    self->template move_construct_at<Base + dispatch_switch_chunk>(other, active);
                }
                return;
            }
#undef NICHES_MOVE_CASE
        }

        fn destroy() noexcept -> void {
            self->template destroy_at<0>(self->active_index());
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
                std::launder(reinterpret_cast<T*>(&self->storage_[payload_offset<idx>()]))->~T();  \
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
                    self->template destroy_at<Base + dispatch_switch_chunk>(active);
                }
                return;
            }
#undef NICHES_DESTROY_CASE
        }

        static constexpr let storage_size = std::max({sizeof(StorageRepresentation<Ts>)...});
        static constexpr let storage_align = std::max({alignof(StorageRepresentation<Ts>)...});
        using DiscriminantStorage = std::conditional_t<is_niche_optimized, Unit, Discriminant>;

        [[no_unique_address]] DiscriminantStorage index_;
        alignas(storage_align) unsigned char storage_[storage_size];
    };

    // Variant<Ts...>'s own niche. Three cases, the first two ultimately
    // expressed as "some spare patterns beyond a valid range in a
    // specific field":
    //
    //  - Niche-optimized storage has no separate tag; the field IS the
    //    donor's own niche field, and everything Variant<Ts...> itself
    //    considers "valid" is the donor's own valid range plus however
    //    many sentinel patterns construct<T> hands out to the other
    //    alternatives (always the first sizeof...(Ts) - 1 spare values,
    //    by construction) - so from an outer consumer's perspective, the
    //    new valid_end is simply the last sentinel actually consumed.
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
                    constexpr let consumed = sizeof...(Ts) - 1;
                    constexpr let new_valid_end = consumed == 0
                                                      ? donor_niche.valid_end
                                                      : nth_spare_value(donor_niche, consumed - 1);
                    return Range::create(donor_niche.offset, donor_niche.width,
                                         donor_niche.valid_start, new_valid_end);
                } else {
                    return Range::create(0, 0, 0, 0);
                }
            } else {
                return Range::create(V::discriminant_offset(), sizeof(typename V::Discriminant), 0,
                                     sizeof...(Ts) - 1);
            }
        }();
        static constexpr let has_niche = available(range) > 0;
    };
} // namespace niches

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_VARIANT_H
