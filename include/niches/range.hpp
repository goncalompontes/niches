//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_RANGE_H
#define NICHES_RANGE_H
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <meta>
#include <type_traits>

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

    // cv-qualification never changes a type's valid-value semantics or
    // its size/alignment, so a cv-qualified alternative transparently
    // inherits its unqualified counterpart's niche - without these,
    // e.g. `const bool` silently reported has_niche=false, since
    // Niche<bool>'s specialization only ever matched the exact
    // unqualified type. Guarded by if constexpr rather than a bare
    // ternary: Niche<T>::range doesn't exist at all on the primary
    // template (has_niche=false, no range member), so unconditionally
    // referencing it would be a hard error whenever the underlying T
    // has no niche, not just a false runtime branch.
    template <typename T> struct Niche<const T> {
        static constexpr let has_niche = Niche<T>::has_niche;
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                return Niche<T>::range;
            } else {
                return Range::create(0, 0, 0, 0);
            }
        }();
    };

    template <typename T> struct Niche<volatile T> {
        static constexpr let has_niche = Niche<T>::has_niche;
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                return Niche<T>::range;
            } else {
                return Range::create(0, 0, 0, 0);
            }
        }();
    };

    template <typename T> struct Niche<const volatile T> {
        static constexpr let has_niche = Niche<T>::has_niche;
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                return Niche<T>::range;
            } else {
                return Range::create(0, 0, 0, 0);
            }
        }();
    };

    // A C-style array isn't a class type, so it's excluded from the
    // generic struct-derive path above even when its element type has a
    // niche - delegates to the element type's own niche unchanged, since
    // element 0 sits at the array's own offset by definition. Multi-
    // dimensional arrays (T[N][M], "array of N T[M]s") fall out for free
    // once this exists, with no separate specialization needed.
    template <typename T, std::size_t N> struct Niche<T[N]> {
        static_assert(N > 0, "a zero-length array has no element to derive a niche from");
        static constexpr let has_niche = Niche<T>::has_niche;
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                return Niche<T>::range;
            } else {
                return Range::create(0, 0, 0, 0);
            }
        }();
    };

    // Hand-written rather than relying on reflecting into std::array's
    // implementation-defined internal layout (version/implementation
    // fragile) - delegates to the element type's own niche, same as
    // Niche<T[N]>. The assumption this relies on (std::array<T, N>'s
    // storage starts at the array object's own address, same as a raw
    // array) is checked using only std::array's public API in a
    // permanent regression test, not just a one-time verification.
    template <typename T, std::size_t N> struct Niche<std::array<T, N>> {
        static_assert(N > 0, "a zero-length array has no element to derive a niche from");
        static constexpr let has_niche = Niche<T>::has_niche;
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                return Niche<T>::range;
            } else {
                return Range::create(0, 0, 0, 0);
            }
        }();
    };

    // std::reference_wrapper<T> has no default constructor and is only
    // constructible from a T&, so it's structurally guaranteed to never
    // hold a null pointer internally - same "always safe" reasoning as
    // NonZero<T>/NonNull<T>, hand-written the same way (not derived via
    // reflection into its private internals).
    template <typename T> struct Niche<std::reference_wrapper<T>> {
        static constexpr let has_niche = true;
        static constexpr let range =
            Range::create(0, sizeof(void*), 1, all_ones_mask(sizeof(void*)));
    };

    // A reference can never be null/unbound in a well-formed program -
    // same "structurally guaranteed non-null" reasoning as NonNull<T>.
    // Width is deliberately sizeof(T*), NOT sizeof(T&): sizeof applied to
    // a reference *type* yields the referent's size per the standard,
    // not the reference's own pointer-sized representation - a mistake
    // that would silently produce the right answer whenever the referent
    // happens to also be pointer-sized (e.g. double&) and only actually
    // corrupt data for smaller referents, which is exactly why this is
    // regression-tested with a small referent (int&) specifically. This
    // relies on a reference's object representation being a plain
    // pointer under the Itanium ABI - not a portable guarantee in
    // general, but a safe one here given this project's hard, permanent
    // GCC-only constraint.
    //
    // Note this is a distinct concern from Variant's own support for
    // holding a reference-typed *alternative* (see variant.hpp's
    // StorageRepresentation): this specialization is what lets a STRUCT
    // MEMBER of reference type contribute a derived niche through the
    // generic struct-derive path above, discovered via reflection -
    // Variant's reference-alternative support has no dependency on this
    // existing at all.
    template <typename T> struct Niche<T&> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(T*), 1, all_ones_mask(sizeof(T*)));
    };

    template <typename T> struct Niche<T&&> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(T*), 1, all_ones_mask(sizeof(T*)));
    };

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

    // Empty marker type, used with [[no_unique_address]] wherever a
    // niche-optimized layout needs to occupy zero bytes for a slot that a
    // tagged fallback would otherwise use for a real discriminant (see
    // Variant and Option) - shared here since the trick isn't specific to
    // either one.
    struct Unit {};
} // namespace niches

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_RANGE_H
