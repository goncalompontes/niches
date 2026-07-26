//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_NICHES_H
#define NICHES_NICHES_H
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

    // A general tagged union over Ts... - correct for any combination of
    // alternative types, with no niche awareness yet: index_ is a real,
    // always-present discriminant. Niche-based elimination of that
    // discriminant, where the specific set of Ts... allows it, is a
    // separate layer to be added on top of this foundation.
    template <typename... Ts> class Variant {
        public:
        template <typename T> static fn create(T value) noexcept -> Variant {
            Variant v(index_of_v<T, Ts...>);
            ::new (static_cast<void*>(&v.storage_)) T(std::move(value));
            return v;
        }

        Variant(const Variant&) = delete;
        fn operator=(const Variant&)->Variant& = delete;

        Variant(Variant&& other) noexcept : index_(other.index_) {
            self->move_construct_from(other);
        }

        fn operator=(Variant&& other) noexcept -> Variant& {
            if (self != &other) {
                self->destroy();
                index_ = other.index_;
                self->move_construct_from(other);
            }
            return *self;
        }

        ~Variant() {
            self->destroy();
        }

        fn index() const noexcept -> std::size_t {
            return self->index_;
        }

        template <typename T> fn holds() const noexcept -> bool {
            return self->index_ == index_of_v<T, Ts...>;
        }

        template <typename T> fn get() & noexcept -> T& {
            assert(self->template holds<T>());
            return *std::launder(reinterpret_cast<T*>(&self->storage_));
        }

        template <typename T> fn get() const& noexcept -> const T& {
            assert(self->template holds<T>());
            return *std::launder(reinterpret_cast<const T*>(&self->storage_));
        }

        private:
        explicit Variant(std::size_t index) noexcept : index_(index) {
        }

        template <std::size_t I = 0> fn move_construct_from(Variant& other) noexcept -> void {
            if constexpr (I < sizeof...(Ts)) {
                if (self->index_ == I) {
                    using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                    ::new (static_cast<void*>(&self->storage_))
                        T(std::move(*std::launder(reinterpret_cast<T*>(&other.storage_))));
                } else {
                    self->template move_construct_from<I + 1>(other);
                }
            }
        }

        template <std::size_t I = 0> fn destroy() noexcept -> void {
            if constexpr (I < sizeof...(Ts)) {
                if (self->index_ == I) {
                    using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                    std::launder(reinterpret_cast<T*>(&self->storage_))->~T();
                } else {
                    self->template destroy<I + 1>();
                }
            }
        }

        static constexpr let storage_size = std::max({sizeof(Ts)...});
        static constexpr let storage_align = std::max({alignof(Ts)...});

        std::size_t index_;
        alignas(storage_align) unsigned char storage_[storage_size];
    };
} // namespace niches

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_NICHES_H
