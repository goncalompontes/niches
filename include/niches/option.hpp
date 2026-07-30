//
// Created by pontes on 7/26/26.
//

#ifndef NICHES_OPTION_H
#define NICHES_OPTION_H
#include <optional>
#include <type_traits>
#include <utility>

#include "niches/range.hpp"
#include "niches/variant.hpp"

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
    // The empty state of an Option<T> - mirrors Rust's literal `None`
    // rather than reusing Variant's own Unit (Unit is a different concept:
    // Variant's internal zero-cost tag marker, not "this Option is
    // empty"). Deliberately its own type, so there's no accidental
    // collision even for Option<Unit>.
    struct None {};

    // The present state of an Option<T>, mirroring Rust's Some(T) as a
    // real, distinct type rather than storing a bare T - Option<T> is
    // built as a Variant<Some<T>, None> below, and it's this distinctness
    // from None that lets that Variant tell the two states apart.
    //
    // The forwarding constructor threads Args... straight into inner's
    // own member-initializer, which works uniformly whether T needs
    // multi-argument construction or is itself a reference (inner is then
    // a reference member, direct-initialized in place). Confirmed
    // empirically this does NOT need the requires(is_reference_v<T>)
    // overload split Variant's own std::in_place_type_t<T> constructor
    // and construct<T> need: those take the argument's *address*, which
    // works regardless of value category and
    // so bypasses reference-binding rules entirely, whereas this is a
    // real reference-member initialization, already checked by the
    // compiler - a value-category mismatch (e.g. Some<int&&> called with
    // a named lvalue) is rejected with an ordinary "cannot bind ...
    // reference" error, no extra machinery required.
    //
    // Opts into DeriveNiche rather than relying on trivial-copyability
    // alone: that's automatic for a plain T (bool, int, pointers, ...),
    // but T is routinely itself an Option<U>/Variant<Us...> - neither is
    // ever trivially copyable by design (both have user-declared move/
    // destroy logic) - and nesting (Option<Option<bool>> collapsing to 1
    // byte, exactly like the old hand-rolled Option<T> did) depends on
    // Some<T> still deriving a niche in that case. This is safe precisely
    // because Niche<T> is already a correct, non-conflicting niche by
    // construction whatever T is - reflecting through `inner` to reuse it
    // is exactly the composable case DeriveNiche exists for, not a "trust
    // me" override of an unverified type.
    template<typename T>
    struct Some: DeriveNiche {
        T inner;

        // An explicit noexcept spec is required here, not optional: a
        // hand-written constructor (unlike an implicitly-defaulted special
        // member) defaults to potentially-throwing regardless of what its
        // body actually does, so leaving this unspecified would make
        // is_nothrow_constructible_v<Some<T>, Args...> - and everything
        // built on it, including Option::create's own honest noexcept -
        // wrongly report false even for a trivially-nothrow T.
        template<typename... Args>
        explicit Some(Args &&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) : inner(
            std::forward<Args>(args)...) {}

        fn operator*() & noexcept -> T & {
            return self->inner;
        }

        fn operator*() const & noexcept -> const T & {
            return self->inner;
        }
    };

    // A niche-aware "maybe a T", built as a thin wrapper around
    // Variant<Some<T>, None> rather than hand-rolled directly on the trait
    // layer. Variant's own get<T>() - the one thing that used to force
    // Option to be a peer rather than a consumer, to avoid a dependency
    // cycle - is gone now, replaced by match()/if_let(), so nothing stops
    // Option from just being Variant's simplest possible case. Every
    // method here is driven through Inner's own match()/if_let(): C++ has
    // no way to add methods to an existing type after the fact the way
    // Rust's impl blocks do, so this class exists specifically to
    // translate Option's Some/None vocabulary into Variant's
    // holds<T>()/match() vocabulary underneath.
    //
    // T may be a plain value, cv-qualified, or a reference/rvalue-
    // reference type - Some<T>'s own reference MEMBER does the work
    // Variant's reference-alternative machinery used to do directly, so
    // there's no separate Option<T&>/Option<T&&> specialization needed
    // anymore; this one primary template covers all of it.
    template<typename T>
    class Option {
        static_assert(!std::is_void_v<std::remove_reference_t<T>>, "Option<T> cannot hold void");

        using Inner = Variant<Some<T>, None>;

        public:
            static constexpr let is_niche_optimized = Inner::is_niche_optimized;

            // Empty state - mirrors std::optional<T>'s own default
            // constructor. Default-constructible regardless of whether T
            // itself is: this only ever constructs Inner's None alternative,
            // never a T.
            Option() noexcept(std::is_nothrow_constructible_v<Inner, std::in_place_type_t<None>>) : inner(
                std::in_place_type<None>) {}

            // Mirrors std::optional<T>(std::nullopt) - an explicit spelling
            // of the same empty state, so `Option<T> o = std::nullopt;` and
            // `o = std::nullopt;` both read the way they would for
            // std::optional.
            Option(std::nullopt_t) noexcept(std::is_nothrow_default_constructible_v<Option>) : Option() {}

            // In-place Some construction - mirrors std::optional<T>(std::
            // in_place, args...), replacing the old static
            // create(Args...) factory with the standard tag-constructor
            // convention. noexcept mirrors Inner's own already-honest
            // promise (via the noexcept-operator, not re-derived by hand) -
            // unlike the old create(), there's no "Option's own potential
            // move-out on return" term to add either: a constructor builds
            // directly into its own `inner` member, no return-by-value step.
            template<typename... Args>
                requires(!std::is_reference_v<T>)
            explicit Option(std::in_place_t,
                            Args &&... args) noexcept(noexcept(Inner(std::in_place_type<Some<T>>,
                                                                     std::forward<Args>(args)...))) : inner(
                std::in_place_type<Some<T>>, std::forward<Args>(args)...) {}

            // Reference-T counterpart. std::forward<T>(referent), not bare
            // referent: a named T&& parameter is itself an lvalue
            // expression, and Some<T>'s constructor does a genuine
            // reference-member binding (unlike Variant::construct<T>'s
            // address-of, which never cared about value category) -
            // forwarding restores the rvalue-ness T=U&& needs, confirmed by
            // this failing to compile without it. No std::type_identity_t
            // wrapping needed here the way Variant's own in_place_type_t
            // reference constructor needs it: T is already fixed as this
            // Option's own class template parameter, never separately
            // deduced from std::in_place_t (which, unlike
            // std::in_place_type_t<T>, carries no type of its own).
            explicit Option(std::in_place_t,
                            T referent) noexcept(noexcept(Inner(std::in_place_type<Some<T>>,
                                                                std::forward<T>(referent))))
                requires std::is_reference_v<T> : inner(std::in_place_type<Some<T>>, std::forward<T>(referent)) {}

            fn has_value() const noexcept -> bool {
                return self->inner.template holds<Some<T>>();
            }

            explicit operator bool() const noexcept {
                return self->has_value();
            }

            // Exhaustive visitor: some_fn is invoked with T& (or T itself if
            // T is already a reference - see Variant::MatchArg) when a value
            // is present, none_fn with zero arguments otherwise. Both must
            // return the same type - checked by Inner::match()'s own
            // static_assert, not re-derived here. A fixed two-role signature
            // rather than Variant::match()'s overload-set dispatch: Some/None
            // is unambiguous by arity alone, so there's nothing for
            // detail::Overloaded to resolve.
            template<typename SomeFn, typename NoneFn>
            fn match(SomeFn &&some_fn, NoneFn &&none_fn) & {
                return self->inner.match([&](Some<T> &s) {
                                             return some_fn(*s);
                                         },
                                         [&](None &) {
                                             return none_fn();
                                         });
            }

            template<typename SomeFn, typename NoneFn>
            fn match(SomeFn &&some_fn, NoneFn &&none_fn) const & {
                return self->inner.match([&](const Some<T> &s) {
                                             return some_fn(*s);
                                         },
                                         [&](const None &) {
                                             return none_fn();
                                         });
            }

            // Rvalue-qualified, for std::move(opt).match(...) or a temporary
            // Option: some_fn gets T&& (a genuine move out of storage) for a
            // plain value T, or the same lvalue T& the &/const& overloads use
            // for a reference T - see move_payload()'s own comment for why.
            template<typename SomeFn, typename NoneFn>
            fn match(SomeFn &&some_fn, NoneFn &&none_fn) && {
                return std::move(self->inner)
                    .match([&](Some<T> &&s) {
                               return some_fn(move_payload(s));
                           },
                           [&](None &&) {
                               return none_fn();
                           });
            }

            // Single-branch visitor - Rust's `if let Some(x) = opt { ... }`.
            template<typename Fn>
            fn if_some(Fn &&func) & -> void {
                self->inner.template if_let<Some<T>>([&](Some<T> &s) {
                    func(*s);
                });
            }

            template<typename Fn>
            fn if_some(Fn &&func) const & -> void {
                self->inner.template if_let<Some<T>>([&](const Some<T> &s) {
                    func(*s);
                });
            }

            // Rvalue-qualified - same move_payload() reasoning as match() &&.
            template<typename Fn>
            fn if_some(Fn &&func) && -> void {
                std::move(self->inner).template if_let<Some<T>>([&](Some<T> &&s) {
                    func(move_payload(s));
                });
            }

            // `if let Some(x) = opt { ... } else { ... }` - unified return type
            // across both branches, same as Variant::if_let's then/else form.
            template<typename ThenFn, typename ElseFn>
            fn if_some(ThenFn &&then_fn, ElseFn &&else_fn) & {
                return self->inner.template if_let<Some<T>>([&](Some<T> &s) {
                                                                return then_fn(*s);
                                                            },
                                                            std::forward<ElseFn>(else_fn));
            }

            template<typename ThenFn, typename ElseFn>
            fn if_some(ThenFn &&then_fn, ElseFn &&else_fn) const & {
                return self->inner.template if_let<Some<T>>(
                    [&](const Some<T> &s) {
                        return then_fn(*s);
                    }, std::forward<ElseFn>(else_fn));
            }

            template<typename ThenFn, typename ElseFn>
            fn if_some(ThenFn &&then_fn, ElseFn &&else_fn) && {
                return std::move(self->inner)
                    .template if_let<Some<T>>([&](Some<T> &&s) {
                                                  return then_fn(move_payload(s));
                                              },
                                              std::forward<ElseFn>(else_fn));
            }

            Option(Option &&other) noexcept(std::is_nothrow_move_constructible_v<Inner>) : inner(
                std::move(other.inner)) {}

            fn operator=(Option &&other) noexcept(std::is_nothrow_move_assignable_v<Inner>) -> Option & {
                self->inner = std::move(other.inner);
                return *self;
            }

            // Variant<Ts...> now supports copy directly (conditionally, when
            // every alternative is copy-constructible - see variant.hpp), so
            // this is a plain forward to Inner's own copy constructor/
            // assignment rather than a hand-rolled match()-based rebuild.
            // For reference T, "copying" correctly means pointing at the
            // same referent (no ownership to duplicate) - already exactly
            // what Some<T>'s own reference member's copy does.
            Option(const Option &other)
                requires std::is_copy_constructible_v<T> : inner(other.inner) {}

            fn operator=(const Option &other)
                -> Option &
                requires std::is_copy_constructible_v<T> {
                self->inner = other.inner;
                return *self;
            }

        private:
            // Correctly-qualified access to an already-moved-out Some<T>&&'s
            // payload for the && overloads above: std::move'd for a plain
            // value T, mirroring Variant::invoke_rvalue - left as the same
            // lvalue the &/const& overloads use for a reference T, since
            // there's no ownership to move for a referent Option never owned
            // in the first place.
            static fn move_payload(Some<T> &s) -> decltype(auto) {
                if constexpr (std::is_reference_v<T>) {
                    return *s;
                } else {
                    return std::move(*s);
                }
            }

            Inner inner;
    };

    // A pure forward: Niche<Variant<Some<T>, None>> already computes the
    // right thing via Niche<Variant<Ts...>>'s existing, unmodified
    // specialization, which in turn already derives Niche<Some<T>> for
    // free through the generic struct-derive path in range.hpp - either
    // because Some<T> is trivially copyable (plain T) or because it opted
    // in via DeriveNiche above (T itself non-trivially-copyable, e.g.
    // Option<U>) - so find_niche's reflection walk locates `inner`
    // automatically either way. No hand-written Niche<Some<T>>
    // specialization needed at all, confirmed empirically for both a
    // value and a reference T.
    template<typename T>
    struct Niche<Option<T>> {
        static constexpr let has_niche = Niche<Variant<Some<T>, None>>::has_niche;
        static constexpr let range = Niche<Variant<Some<T>, None>>::range;
    };
} // namespace niches

#pragma pop_macro("self")
#pragma pop_macro("fn")
#pragma pop_macro("let")

#endif // NICHES_OPTION_H
