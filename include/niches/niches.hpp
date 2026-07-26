//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_NICHES_H
#define NICHES_NICHES_H
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <meta>
#include <tuple>
#include <type_traits>
#include <utility>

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
    struct Range {
        std::size_t offset;
        std::size_t width;
        std::uint64_t valid_start;
        std::uint64_t valid_end;

        static constexpr fn create(std::size_t offset, std::size_t width, std::uint64_t valid_start,
                                   std::uint64_t valid_end) -> Range {
            return {.offset = offset,
                    .width = width,
                    .valid_start = valid_start,
                    .valid_end = valid_end};
        }
    };

    template <typename T> struct Niche {
        static constexpr let has_niche = false;
    };

    // Inherit from this to opt a type you own into automatic niche
    // derivation without writing a separate AllowNicheDerivation<T>
    // specialization - `struct MyType : niches::DeriveNiche { ... };`.
    // Only meaningful for types that aren't already trivially copyable
    // (those are covered automatically); see AllowNicheDerivation for why
    // this is opt-in at all.
    struct DeriveNiche {};

    // Gate for the automatic, no-annotation derive path: trivially
    // copyable types are always safe to peek/poke bytes on (the object
    // representation *is* the value - same guarantee std::memcpy and
    // atomics already rely on), so those are covered unconditionally. Any
    // other class type must opt in explicitly, either by inheriting from
    // DeriveNiche (the default check here already recognizes that) or, for
    // a type you can't modify - a third-party type - by specializing this
    // trait directly. Opting in a type that isn't actually safe (one whose
    // "spare-looking" bytes are secretly meaningful in some state, e.g. an
    // SSO buffer) means the derived niche will silently corrupt that type
    // the first time something writes a sentinel into it - only opt in a
    // type you've verified is safe to treat as raw bytes.
    template <typename T> struct AllowNicheDerivation {
        static constexpr let value = std::is_base_of_v<DeriveNiche, T>;
    };

    static fn constexpr all_ones_mask(const std::size_t width)->std::uint64_t {
        return width >= sizeof(std::uint64_t) ? ~std::uint64_t{0}
                                              : (std::uint64_t{1} << (width * 8)) - 1;
    }

    template <> struct Niche<bool> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(bool), 0, 1);
    };

    template <typename T> class NonZero {
        static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>);

        public:
        static fn create(T value) noexcept -> NonZero {
            assert(value != 0);
            return NonZero(value);
        }

        fn get() const noexcept -> T {
            return self->value;
        }

        private:
        explicit NonZero(T value) noexcept : value(value) {
        }

        T value;
    };

    template <typename T> struct Niche<NonZero<T>> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(T), 1, all_ones_mask(sizeof(T)));
    };

    template <typename T> class NonNull {
        public:
        static fn create(T* ptr) noexcept -> NonNull {
            return NonNull(ptr);
        }

        fn get() const noexcept -> T* {
            return self->ptr;
        }

        private:
        explicit NonNull(T* ptr) noexcept : ptr(ptr) {
        }

        T* ptr;
    };

    template <typename T> struct Niche<NonNull<T>> {
        static constexpr let has_niche = true;
        // valid_start/valid_end describe what's VALID, not what's excluded:
        // {0, 0} would mean "only the null pattern is a legal pointer",
        // exactly backwards. Same shape as NonZero<T> - exclude only the
        // all-zero pattern - so valid = [1, all_ones_mask(width)].
        static constexpr let range = Range::create(0, sizeof(T*), 1, all_ones_mask(sizeof(T*)));
    };

    // Real leaf niches are never zero bytes wide (bool/NonZero/NonNull are
    // all sizeof(something) >= 1), so an all-zero Range unambiguously means
    // "nothing found" - used below both as find_niche's starting value and
    // as how Niche<T> derives has_niche from it without a second walk.
    template <typename T> constexpr fn find_niche() -> Range {
        let result = Range::create(0, 0, 0, 0);
        let found = false;
        // unchecked, not current(): the derive mechanism applies uniformly
        // to any class type with no opt-in, so it must be able to see
        // private/protected members too - current() would silently (not
        // an error) skip anything not accessible from here, which isn't a
        // friend of arbitrary T.
        constexpr let ctx = std::meta::access_context::unchecked();

        // Bases first, since they physically precede a type's own members
        // in the overwhelmingly common layout. Virtual bases are skipped
        // entirely, never treated as niche candidates: a virtual base's
        // offset is only meaningful relative to the most-derived object,
        // not to T reflected in isolation - the same T used as a base of
        // two different further-derived types can legitimately report two
        // different offsets for the same shared virtual base, neither of
        // which necessarily matches where it actually lives once embedded.
        // is_trivially_copyable_v already excludes virtual inheritance from
        // the automatic path (copying a virtual base needs runtime vtable
        // info, so it can't be trivial), so this only matters for
        // explicitly opted-in types - and even then, the offset can't be
        // trusted, so it's never a candidate, opted in or not.
        template for (constexpr let base : define_static_array(std::meta::bases_of(^^T, ctx))) {
            if constexpr (!std::meta::is_virtual(base)) {
                using BaseType = [:std::meta::type_of(base):];
                if constexpr (Niche<BaseType>::has_niche) {
                    if (!found) {
                        constexpr auto inner = Niche<BaseType>::range;
                        result = Range::create(std::meta::offset_of(base).bytes + inner.offset,
                                               inner.width, inner.valid_start, inner.valid_end);
                        found = true;
                    }
                }
            }
        }

        template for (constexpr let member :
                      define_static_array(std::meta::nonstatic_data_members_of(^^T, ctx))) {
            using MemberType = [:std::meta::type_of(member):];
            if constexpr (Niche<MemberType>::has_niche) {
                if (!found) {
                    constexpr auto inner = Niche<MemberType>::range;
                    result = Range::create(std::meta::offset_of(member).bytes + inner.offset,
                                           inner.width, inner.valid_start, inner.valid_end);
                    found = true;
                }
            }
        }
        return result;
    }

    template <typename T>
        requires std::is_class_v<T> &&
                 (std::is_trivially_copyable_v<T> || AllowNicheDerivation<T>::value)
    struct Niche<T> {
        static constexpr let range = find_niche<T>();
        static constexpr let has_niche = range.width != 0;
    };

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

    // Total bit patterns representable in `width` bytes, mod 2^64: for
    // width >= 8 this wraps to 0, which is the correct modular stand-in for
    // 2^64 itself (can't represent 2^64 directly in a std::uint64_t), and
    // available() below relies on that wraparound rather than working
    // around it.
    static fn constexpr total_patterns(std::size_t width)->std::uint64_t {
        return width >= sizeof(std::uint64_t) ? std::uint64_t{0}
                                              : (std::uint64_t{1} << (width * 8));
    }

    // How many distinct bit patterns a niche has left to give out. Used to
    // check whether a niche can absorb enough reserved sentinel values for
    // however many alternatives need one - the same role rustc_abi's
    // Niche::available() plays in deciding whether niche-filling layout is
    // even possible for a given enum.
    static fn constexpr available(Range range)->std::uint64_t {
        let total = total_patterns(range.width);
        let valid_span = range.valid_start <= range.valid_end
                             ? (range.valid_end - range.valid_start + 1)
                             : (total - range.valid_start) + (range.valid_end + 1);
        return total - valid_span;
    }

    // The Nth (0-indexed) spare pattern a niche has to give out, walking
    // forward from valid_end - the same starting point available() counts
    // from, so a caller that reserves n in [0, available(range)) can never
    // walk into a value inside [valid_start, valid_end], wrap-around
    // included. For width >= 8, total_patterns wraps to 0 (its 2^64
    // stand-in) and plain std::uint64_t overflow already implements the
    // same modular wraparound the explicit `% total` does for narrower
    // widths, so that case skips the modulo rather than dividing by zero.
    static fn constexpr nth_spare_value(Range range, std::uint64_t n)->std::uint64_t {
        let total = total_patterns(range.width);
        let candidate = range.valid_end + 1 + n;
        return total == 0 ? candidate : candidate % total;
    }

    // Whether value falls inside [valid_start, valid_end], honoring the
    // same wrap-around convention as available()/nth_spare_value.
    static fn constexpr value_in_range(std::uint64_t value, std::uint64_t valid_start,
                                       std::uint64_t valid_end)
        ->bool {
        return valid_start <= valid_end ? (value >= valid_start && value <= valid_end)
                                        : (value >= valid_start || value <= valid_end);
    }

    static fn constexpr align_up(std::size_t offset, std::size_t alignment)->std::size_t {
        return (offset + alignment - 1) / alignment * alignment;
    }

    // Whether an alternative of (alt_size, alt_align) can be placed inside
    // a storage_size-byte buffer without touching [niche.offset,
    // niche.offset + niche.width) - that region is the only thing telling
    // apart "the donor is active" from "one specific other alternative is
    // active", so nothing else may write there.
    static fn constexpr fits_around_niche(std::size_t alt_size, std::size_t alt_align, Range niche,
                                          std::size_t storage_size)
        ->bool {
        let fits_before = alt_size <= niche.offset;
        let after_start = align_up(niche.offset + niche.width, alt_align);
        let fits_after = after_start + alt_size <= storage_size;
        return fits_before || fits_after;
    }

    // Which of Ts... is the "donor": the largest by sizeof, first one found
    // on a tie - mirroring rustc's own primary heuristic of searching the
    // largest variant's fields for a usable niche, rather than an
    // exhaustive search over every variant.
    template <typename... Ts> constexpr fn donor_index() -> std::size_t {
        let sizes = std::array{sizeof(Ts)...};
        let best = std::size_t{0};
        for (let i = std::size_t{1}; i < sizeof...(Ts); ++i) {
            if (sizes[i] > sizes[best]) {
                best = i;
            }
        }
        return best;
    }

    // Whether Variant<Ts...> can drop its explicit discriminant entirely:
    // the donor must have a niche with enough spare values for every other
    // alternative (one reserved sentinel each), and each of those other
    // alternatives must individually fit around the donor's niche field
    // without overlapping it. Mirrors rustc's tagged-vs-niche-filling
    // layout decision - this doesn't yet implement the niche-optimized
    // storage itself, just the compile-time decision of whether it's
    // possible.
    template <typename... Ts> struct VariantLayout {
        static constexpr let storage_size = std::max({sizeof(Ts)...});
        static constexpr let storage_align = std::max({alignof(Ts)...});
        static constexpr let donor = donor_index<Ts...>();
        using Donor = std::tuple_element_t<donor, std::tuple<Ts...>>;

        template <std::size_t I = 0> static constexpr fn all_others_fit(Range niche) -> bool {
            if constexpr (I >= sizeof...(Ts)) {
                return true;
            } else if constexpr (I == donor) {
                return all_others_fit<I + 1>(niche);
            } else {
                using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                return fits_around_niche(sizeof(T), alignof(T), niche, storage_size) &&
                       all_others_fit<I + 1>(niche);
            }
        }

        static constexpr let niche_optimizable = [] {
            if constexpr (!Niche<Donor>::has_niche) {
                return false;
            } else {
                constexpr let niche = Niche<Donor>::range;
                return available(niche) >= sizeof...(Ts) - 1 && all_others_fit<0>(niche);
            }
        }();
    };

    // The smallest unsigned integer type that can represent Count distinct
    // discriminant values (0..Count-1) - mirrors rustc's own minimal-width
    // tag selection instead of always paying for a full std::size_t.
    template <std::size_t Count>
    using DiscriminantType =
        std::conditional_t<(Count <= 256), std::uint8_t,
                           std::conditional_t<(Count <= 65536), std::uint16_t,
                                              std::conditional_t<(Count <= (std::size_t{1} << 32)),
                                                                 std::uint32_t, std::uint64_t>>>;

    // Empty marker occupying the discriminant slot when Variant<Ts...> is
    // niche-optimized: paired with [[no_unique_address]] below, it makes
    // that slot take zero bytes, since niche-optimized storage keeps no
    // separate tag field at all - "which alternative is active" is read
    // back out of the donor's own niche bytes instead.
    struct NoDiscriminant {};

    // A general tagged union over Ts..., correct for any combination of
    // alternative types. When VariantLayout<Ts...>::niche_optimizable is
    // true, storage drops its discriminant field entirely and reuses the
    // donor alternative's own niche field as the tag: the donor's own
    // valid pattern means "the donor is active", and each other
    // alternative gets one reserved sentinel pattern (drawn from the
    // niche's spare values via nth_spare_value) written into that same
    // field, with its payload placed immediately before or after the
    // niche field per fits_around_niche's decision. Otherwise, storage
    // keeps an explicit discriminant, shrunk to the smallest type that
    // fits sizeof...(Ts) values - and even then, Niche<Variant<Ts...>>
    // below still exposes whatever spare patterns that shrunk field has
    // left as a niche of its own.
    template <typename... Ts> class Variant {
        public:
        using Discriminant = DiscriminantType<sizeof...(Ts)>;
        using Layout = VariantLayout<Ts...>;
        static constexpr let is_niche_optimized = Layout::niche_optimizable;

        template <typename T> static fn create(T value) noexcept -> Variant {
            Variant v;
            v.template construct<T>(std::move(value));
            return v;
        }

        Variant(const Variant&) = delete;
        fn operator=(const Variant&)->Variant& = delete;

        Variant(Variant&& other) noexcept {
            self->move_construct_from(other);
        }

        fn operator=(Variant&& other) noexcept -> Variant& {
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
            return self->active_index() == index_of_v<T, Ts...>;
        }

        template <typename T> fn get() & noexcept -> T& {
            assert(self->template holds<T>());
            constexpr let offset = payload_offset<index_of_v<T, Ts...>>();
            return *std::launder(reinterpret_cast<T*>(&self->storage_[offset]));
        }

        template <typename T> fn get() const& noexcept -> const T& {
            assert(self->template holds<T>());
            constexpr let offset = payload_offset<index_of_v<T, Ts...>>();
            return *std::launder(reinterpret_cast<const T*>(&self->storage_[offset]));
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
        // for it.
        template <std::size_t I> static constexpr fn payload_offset() -> std::size_t {
            if constexpr (!is_niche_optimized || I == Layout::donor) {
                return 0;
            } else {
                using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                constexpr let niche = Niche<typename Layout::Donor>::range;
                if constexpr (sizeof(T) <= niche.offset) {
                    return 0;
                } else {
                    return align_up(niche.offset + niche.width, alignof(T));
                }
            }
        }

        // Marks alternative I as the active one, without touching any
        // payload bytes - split out from construct<T> below so
        // move_construct_at can move a payload directly in place (no
        // intermediate by-value parameter, and so no extra move/destroy
        // of a temporary) while still sharing this exact tagging logic.
        template <std::size_t I> fn mark_active() noexcept -> void {
            if constexpr (!is_niche_optimized) {
                self->index_ = static_cast<Discriminant>(I);
            } else if constexpr (I != Layout::donor) {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                self->write_bytes(&self->storage_[niche.offset], niche.width,
                                  self->template non_donor_sentinel<I>());
            }
        }

        template <typename T> fn construct(T value) noexcept -> void {
            constexpr let i = index_of_v<T, Ts...>;
            self->template mark_active<i>();
            constexpr let offset = payload_offset<i>();
            ::new (static_cast<void*>(&self->storage_[offset])) T(std::move(value));
        }

        // Which alternative is active right now. For the tagged layout
        // this is just the stored field; for niche-optimized storage it's
        // read back out of the donor's niche bytes - a pattern inside the
        // donor's own valid range means the donor is active, and any
        // other specific reserved pattern identifies exactly one other
        // alternative.
        fn active_index() const noexcept -> std::size_t {
            if constexpr (!is_niche_optimized) {
                return static_cast<std::size_t>(self->index_);
            } else {
                constexpr let niche = Niche<typename Layout::Donor>::range;
                let tag = read_bytes(&self->storage_[niche.offset], niche.width);
                if (value_in_range(tag, niche.valid_start, niche.valid_end)) {
                    return Layout::donor;
                }
                return self->template match_sentinel<0>(tag);
            }
        }

        template <std::size_t I = 0>
        fn match_sentinel(std::uint64_t tag) const noexcept -> std::size_t {
            if constexpr (I >= sizeof...(Ts)) {
                // Unreachable for a Variant that was actually constructed
                // through create<T>/move - every live object's niche bytes
                // are either the donor's own valid pattern or one of the
                // sentinels handed out in construct<T>.
                assert(false && "no alternative matches this Variant's niche tag");
                return I;
            } else if constexpr (I == Layout::donor) {
                return self->template match_sentinel<I + 1>(tag);
            } else {
                return tag == non_donor_sentinel<I>() ? I
                                                      : self->template match_sentinel<I + 1>(tag);
            }
        }

        fn move_construct_from(Variant& other) noexcept -> void {
            self->template move_construct_at<0>(other, other.active_index());
        }

        template <std::size_t I = 0>
        fn move_construct_at(Variant& other, std::size_t active) noexcept -> void {
            if constexpr (I < sizeof...(Ts)) {
                if (active == I) {
                    using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                    self->template mark_active<I>();
                    constexpr let offset = payload_offset<I>();
                    ::new (static_cast<void*>(&self->storage_[offset]))
                        T(std::move(*std::launder(reinterpret_cast<T*>(&other.storage_[offset]))));
                } else {
                    self->template move_construct_at<I + 1>(other, active);
                }
            }
        }

        fn destroy() noexcept -> void {
            self->template destroy_at<0>(self->active_index());
        }

        template <std::size_t I = 0> fn destroy_at(std::size_t active) noexcept -> void {
            if constexpr (I < sizeof...(Ts)) {
                if (active == I) {
                    using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                    std::launder(reinterpret_cast<T*>(&self->storage_[payload_offset<I>()]))->~T();
                } else {
                    self->template destroy_at<I + 1>(active);
                }
            }
        }

        static constexpr let storage_size = std::max({sizeof(Ts)...});
        static constexpr let storage_align = std::max({alignof(Ts)...});
        using DiscriminantStorage =
            std::conditional_t<is_niche_optimized, NoDiscriminant, Discriminant>;

        [[no_unique_address]] DiscriminantStorage index_;
        alignas(storage_align) unsigned char storage_[storage_size];
    };

    // Variant<Ts...>'s own niche. Two cases, both ultimately expressed as
    // "some spare patterns beyond a valid range in a specific field":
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
    //  - Otherwise, it's the shrunk discriminant's own spare capacity, as
    //    established when Discriminant was first shrunk.
    template <typename... Ts> struct Niche<Variant<Ts...>> {
        using V = Variant<Ts...>;
        using Layout = VariantLayout<Ts...>;

        static constexpr let range = [] {
            if constexpr (Layout::niche_optimizable) {
                constexpr let donor_niche = Niche<typename Layout::Donor>::range;
                constexpr let consumed = sizeof...(Ts) - 1;
                constexpr let new_valid_end = consumed == 0
                                                  ? donor_niche.valid_end
                                                  : nth_spare_value(donor_niche, consumed - 1);
                return Range::create(donor_niche.offset, donor_niche.width, donor_niche.valid_start,
                                     new_valid_end);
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

#endif // NICHES_NICHES_H
