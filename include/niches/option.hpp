//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_OPTION_H
#define NICHES_OPTION_H
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
    // A niche-aware "maybe a T", built directly on the same trait-layer
    // primitives Variant<Ts...> itself is built on (Range, Niche<T>,
    // available, nth_spare_value, value_in_range) rather than on top of
    // Variant - deliberately NOT implemented as Variant<T, Unit>. Variant
    // needs Option<T&> as get<T>()'s return type, so an Option-on-Variant
    // implementation would create a real dependency cycle; worse,
    // Option<T&> fundamentally can't be expressed as a Variant<T&, Unit>
    // instantiation at all, since a reference-typed alternative has no
    // object representation for Variant's placement-new-based storage
    // model to construct in the first place (see variant.hpp's
    // StorageRepresentation). Option and Variant are peers sharing a
    // foundation, not one built on the other.
    //
    // Simpler than Variant throughout - there's always exactly one
    // payload type, so there's no donor search, no before/after
    // placement decision, no multi-way sentinel dispatch:
    //  - Niche-optimized (Niche<T>::has_niche): storage is just T's own
    //    bytes, no separate tag at all. "Empty" is represented by
    //    writing T's own single reserved spare pattern (nth_spare_value
    //    at index 0) into T's own niche field; "has a value" is read
    //    back by checking whether that field's current bytes fall inside
    //    T's own valid range.
    //  - Otherwise: a plain bool tag, [[no_unique_address]]-collapsible
    //    to zero bytes in the niche-optimized case via Unit. Even the
    //    tagged case exposes a real niche of its own (see
    //    Niche<Option<T>> below) - the bool tag's own spare byte
    //    patterns [2, 255], the same "shrink then still expose a niche"
    //    trick Variant's own tagged discriminant already uses.
    template <typename T> class Option {
        public:
        static_assert(!std::is_reference_v<T>,
                      "use the Option<T&> partial specialization for reference types");
        static_assert(!std::is_void_v<T>, "Option<T> cannot hold void");

        static constexpr let is_niche_optimized = Niche<T>::has_niche;

        // noexcept covers both constructing T AND the implicit move of
        // the whole Option out of this function via `return o;` - same
        // reasoning as Variant::create's noexcept spec (NRVO is never
        // guaranteed, so Option's own move constructor genuinely runs
        // when the compiler doesn't elide it).
        template <typename... Args>
        static fn create(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...> &&
                                                  std::is_nothrow_move_constructible_v<T>)
            -> Option {
            Option o;
            o.construct(std::forward<Args>(args)...);
            return o;
        }

        static fn empty() noexcept(std::is_nothrow_move_constructible_v<T>) -> Option {
            Option o;
            o.mark_empty();
            return o;
        }

        fn has_value() const noexcept -> bool {
            if constexpr (!is_niche_optimized) {
                return self->has_value_;
            } else {
                constexpr let niche = Niche<T>::range;
                let tag = read_bytes(&self->storage_[niche.offset], niche.width);
                return value_in_range(tag, niche.valid_start, niche.valid_end);
            }
        }

        explicit operator bool() const noexcept {
            return self->has_value();
        }

        // Unchecked accessors, matching NonZero<T>/NonNull<T>'s own
        // .get() convention already in this file - Variant::get<T>()
        // wrapping ITS result in an Option is the actual safety fix
        // this project needed; Option::get() itself staying assert-gated
        // (not panic-free) is consistent with how every other leaf
        // wrapper here already behaves.
        fn get() & noexcept -> T& {
            assert(self->has_value());
            return *std::launder(reinterpret_cast<T*>(&self->storage_));
        }

        fn get() const& noexcept -> const T& {
            assert(self->has_value());
            return *std::launder(reinterpret_cast<const T*>(&self->storage_));
        }

        // Only meaningful (and only ever called) when !is_niche_optimized -
        // public so Niche<Option<T>> can locate the tag field without
        // needing friend access, mirroring Variant::discriminant_offset().
        static constexpr fn tag_offset() -> std::size_t {
            return offsetof(Option, has_value_);
        }

        Option(Option&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
            self->move_construct_from(other);
        }

        fn operator=(Option&& other) noexcept(std::is_nothrow_move_constructible_v<T>)->Option& {
            if (self != &other) {
                self->destroy();
                self->move_construct_from(other);
            }
            return *self;
        }

        ~Option() {
            self->destroy();
        }

        // Conditionally present via a trailing requires-clause rather
        // than always-declared-then-deleted, so
        // std::is_copy_constructible_v<Option<T>> correctly reports
        // false for a move-only T (generic code like
        // std::vector<Option<T>> needs this to pick move-based
        // reallocation) rather than reporting true for a constructor
        // that's actually unusable.
        Option(const Option& other)
            requires std::is_copy_constructible_v<T>
        {
            self->copy_construct_from(other);
        }

        fn operator=(const Option& other)
            ->Option&
            requires std::is_copy_constructible_v<T>
        {
            if (self != &other) {
                self->destroy();
                self->copy_construct_from(other);
            }
            return *self;
        }

        private:
        Option() noexcept = default;

        // Same reasoning as Variant's read_bytes/write_bytes: the niche
        // field's bytes are read/written as a plain memcpy'd integer
        // rather than through a typed pointer, since in the empty state
        // there's no live T there for a typed access to be valid.
        static fn read_bytes(const unsigned char* p, std::size_t width) -> std::uint64_t {
            let v = std::uint64_t{0};
            std::memcpy(&v, p, width);
            return v;
        }

        static fn write_bytes(unsigned char* p, std::size_t width, std::uint64_t v) -> void {
            std::memcpy(p, &v, width);
        }

        template <typename... Args>
        fn construct(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) -> void {
            if constexpr (!is_niche_optimized) {
                self->has_value_ = true;
            }
            ::new (static_cast<void*>(&self->storage_)) T(std::forward<Args>(args)...);
        }

        fn mark_empty() noexcept -> void {
            if constexpr (!is_niche_optimized) {
                self->has_value_ = false;
            } else {
                constexpr let niche = Niche<T>::range;
                self->write_bytes(
                    &self->storage_[niche.offset], niche.width, nth_spare_value(niche, 0));
            }
        }

        fn move_construct_from(Option& other) noexcept(std::is_nothrow_move_constructible_v<T>)
            -> void {
            if (other.has_value()) {
                self->construct(std::move(*std::launder(reinterpret_cast<T*>(&other.storage_))));
            } else {
                self->mark_empty();
            }
        }

        fn copy_construct_from(const Option& other) -> void {
            if (other.has_value()) {
                self->construct(*std::launder(reinterpret_cast<const T*>(&other.storage_)));
            } else {
                self->mark_empty();
            }
        }

        fn destroy() noexcept -> void {
            if (self->has_value()) {
                std::launder(reinterpret_cast<T*>(&self->storage_))->~T();
            }
        }

        using Tag = std::conditional_t<is_niche_optimized, Unit, bool>;
        [[no_unique_address]] Tag has_value_;
        alignas(alignof(T)) unsigned char storage_[sizeof(T)];
    };

    // Two cases, both ultimately "some spare patterns beyond a valid
    // range in a specific field", exactly mirroring Niche<Variant<Ts...>>
    // below in variant.hpp:
    //  - Niche-optimized: this is Niche<Variant<Ts...>>'s niche-optimized
    //    formula with `consumed` hardcoded to 1 (Option only ever
    //    reserves exactly one sentinel - the "empty" state), not a new
    //    derivation.
    //  - Otherwise, it's the bool tag's own spare capacity ([2, 255]),
    //    the same "shrink the tag, then still expose a niche in it"
    //    reasoning as Variant's shrunk discriminant.
    template <typename T> struct Niche<Option<T>> {
        static constexpr let range = [] {
            if constexpr (Niche<T>::has_niche) {
                constexpr let inner = Niche<T>::range;
                return Range::create(inner.offset, inner.width, inner.valid_start,
                                     nth_spare_value(inner, 0));
            } else {
                return Range::create(Option<T>::tag_offset(), sizeof(bool), 0, 1);
            }
        }();
        static constexpr let has_niche = available(range) > 0;
    };

    // A raw T&/T&& can't be placement-new'd (references aren't objects),
    // so these can't share Option<T>'s storage model at all - hand-
    // written instead, exactly like NonZero<T>/NonNull<T> are, using the
    // same "0 is structurally never a valid pointer" sentinel reasoning,
    // never touching the generic Niche<T> machinery. Unconditionally
    // copyable (copying a pointer has no ownership concern), unlike
    // Option<T> which is only conditionally copyable.
    template <typename T> class Option<T&> {
        public:
        static constexpr fn create(T& referent) noexcept -> Option {
            return Option(&referent);
        }

        static constexpr fn empty() noexcept -> Option {
            return Option(nullptr);
        }

        fn has_value() const noexcept -> bool {
            return self->ptr_ != nullptr;
        }

        explicit operator bool() const noexcept {
            return self->has_value();
        }

        fn get() const noexcept -> T& {
            assert(self->has_value());
            return *self->ptr_;
        }

        private:
        explicit constexpr Option(T* ptr) noexcept : ptr_(ptr) {
        }

        T* ptr_;
    };

    // Mirrors Option<T&> exactly (same internal T* representation); see
    // Variant<Ts...>'s own T&& handling for the same confirmed-real
    // danger this shares - create<T&&>(a prvalue) dangles silently, with
    // zero compiler warning, since the temporary's lifetime ends before
    // this function returns. Prefer binding to a named local first.
    template <typename T> class Option<T&&> {
        public:
        static constexpr fn create(T&& referent) noexcept -> Option {
            return Option(&referent);
        }

        static constexpr fn empty() noexcept -> Option {
            return Option(nullptr);
        }

        fn has_value() const noexcept -> bool {
            return self->ptr_ != nullptr;
        }

        explicit operator bool() const noexcept {
            return self->has_value();
        }

        fn get() const noexcept -> T& {
            assert(self->has_value());
            return *self->ptr_;
        }

        private:
        explicit constexpr Option(T* ptr) noexcept : ptr_(ptr) {
        }

        T* ptr_;
    };

    // Same shape as Niche<NonNull<T>> - both wrap a pointer that's
    // structurally guaranteed non-null (Option<T&>/Option<T&&>'s empty
    // state is the only way that pointer is ever null, and that's
    // exactly the state this niche excludes). Free once the T*
    // representation is settled: any struct containing an Option<T&>/
    // Option<T&&> member picks up a derived niche automatically through
    // the existing generic struct-derive path, no new reflection code
    // needed.
    template <typename T> struct Niche<Option<T&>> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(T*), 1, all_ones_mask(sizeof(T*)));
    };

    template <typename T> struct Niche<Option<T&&>> {
        static constexpr let has_niche = true;
        static constexpr let range = Range::create(0, sizeof(T*), 1, all_ones_mask(sizeof(T*)));
    };
} // namespace niches

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_OPTION_H
