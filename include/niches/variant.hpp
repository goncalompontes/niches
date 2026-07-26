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
        using DiscriminantStorage = std::conditional_t<is_niche_optimized, Unit, Discriminant>;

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

#endif // NICHES_VARIANT_H
