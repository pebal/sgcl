//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own <mdspan> (C++23 [views.multidim], with C++26's dims),
// written from the standard's wording, for a build whose standard library
// has none (sgcl/core/mdspan.h chooses, DESIGN 528 and 611): extents,
// dextents, layout_left, layout_right, layout_stride, default_accessor and
// mdspan, with C++26's deduction of static extents from integral constants
// (P3029). Preconditions are Debug assertions. C++20 has no operator[] of
// several arguments: there an mdspan is indexed by an array or a span of
// indices (and by the indices themselves where the compiler has C++23's).
#pragma once

#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <utility>

#if defined(_MSC_VER) && !defined(__clang__)
#define SGCL_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define SGCL_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

namespace sgcl::inline v1::detail::md {
    using std::dynamic_extent;

    // A signed or unsigned integer type ([basic.fundamental])
    template<class T>
    concept IndexInteger = std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char>
                           && !std::is_same_v<T, wchar_t> && !std::is_same_v<T, char8_t>
                           && !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t>;

    // An argument that converts to the index type without throwing
    template<class From, class To>
    concept IndexFrom = std::is_convertible_v<From, To> && std::is_nothrow_constructible_v<To, From>;

    template<class IndexType, class V>
    constexpr bool representable(V v) noexcept {
        if constexpr (std::is_signed_v<V>) {
            if (v < 0) {
                return false;
            }
        }
        using U = std::make_unsigned_t<IndexType>;
        return static_cast<std::make_unsigned_t<std::common_type_t<V, int>>>(v) <= U(std::numeric_limits<IndexType>::max());
    }

    template<class IndexType, size_t... Extents>
    class extents {
        static_assert(IndexInteger<IndexType>, "sgcl::extents: IndexType is a signed or unsigned integer type");
        static_assert(((Extents == dynamic_extent || representable<IndexType>(Extents)) && ...),
                      "sgcl::extents: a static extent the index type cannot hold");

        static constexpr size_t Rank = sizeof...(Extents);
        static constexpr std::array<size_t, Rank> Static = {Extents...};
        static constexpr size_t RankDynamic = ((Extents == dynamic_extent ? 1 : 0) + ... + 0);

        // dynamic-index(i): the dynamic extents before i
        static constexpr std::array<size_t, Rank + 1> DynamicIndex = [] {
            std::array<size_t, Rank + 1> d{};
            for (size_t i = 0; i < Rank; ++i) {
                d[i + 1] = d[i] + (Static[i] == dynamic_extent ? 1 : 0);
            }
            return d;
        }();

        // dynamic-index-inv(d): the rank index of the d-th dynamic extent
        static constexpr std::array<size_t, RankDynamic> DynamicInverse = [] {
            std::array<size_t, RankDynamic> inv{};
            size_t d = 0;
            for (size_t i = 0; i < Rank; ++i) {
                if (Static[i] == dynamic_extent) {
                    inv[d++] = i;
                }
            }
            return inv;
        }();

    public:
        using index_type = IndexType;
        using size_type = std::make_unsigned_t<index_type>;
        using rank_type = size_t;

        static constexpr rank_type rank() noexcept { return Rank; }
        static constexpr rank_type rank_dynamic() noexcept { return RankDynamic; }

        static constexpr size_t static_extent(rank_type i) noexcept {
            assert(i < Rank && "sgcl::extents::static_extent: not a rank index");
            return Static[i];
        }

        constexpr index_type extent(rank_type i) const noexcept {
            assert(i < Rank && "sgcl::extents::extent: not a rank index");
            if constexpr (Rank == 0) {
                return 0;
            } else {
                return Static[i] == dynamic_extent ? _dynamic[DynamicIndex[i]] : index_type(Static[i]);
            }
        }

        constexpr extents() noexcept = default;

        template<class OtherIndexType, size_t... OtherExtents>
        requires(sizeof...(OtherExtents) == Rank && ((OtherExtents == dynamic_extent || Extents == dynamic_extent || OtherExtents == Extents) && ...))
        constexpr explicit((((Extents != dynamic_extent) && (OtherExtents == dynamic_extent)) || ...)
                           || (std::numeric_limits<index_type>::max() < std::numeric_limits<OtherIndexType>::max()))
            extents(const extents<OtherIndexType, OtherExtents...>& other) noexcept {
            if constexpr (Rank != 0) {
                for (size_t r = 0; r < Rank; ++r) {
                    assert((Static[r] == dynamic_extent || size_t(other.extent(r)) == Static[r]) && "sgcl::extents: a static extent differs");
                    assert(representable<index_type>(other.extent(r)) && "sgcl::extents: an extent the index type cannot hold");
                    if (Static[r] == dynamic_extent) {
                        _dynamic[DynamicIndex[r]] = static_cast<index_type>(other.extent(r));
                    }
                }
            }
        }

        template<class... OtherIndexTypes>
        requires((IndexFrom<OtherIndexTypes, index_type> && ...) && (sizeof...(OtherIndexTypes) == RankDynamic || sizeof...(OtherIndexTypes) == Rank))
        constexpr explicit extents(OtherIndexTypes... exts) noexcept {
            const std::array<index_type, sizeof...(OtherIndexTypes)> values{static_cast<index_type>(std::move(exts))...};
            _set(values);
        }

        template<class OtherIndexType, size_t N>
        requires(IndexFrom<const OtherIndexType&, index_type> && (N == RankDynamic || N == Rank))
        constexpr explicit(N != RankDynamic) extents(std::span<OtherIndexType, N> exts) noexcept {
            _set(exts);
        }

        template<class OtherIndexType, size_t N>
        requires(IndexFrom<const OtherIndexType&, index_type> && (N == RankDynamic || N == Rank))
        constexpr explicit(N != RankDynamic) extents(const std::array<OtherIndexType, N>& exts) noexcept {
            _set(exts);
        }

        template<class OtherIndexType, size_t... OtherExtents>
        friend constexpr bool operator==(const extents& a, const extents<OtherIndexType, OtherExtents...>& b) noexcept {
            if constexpr (Rank != sizeof...(OtherExtents)) {
                return false;
            } else {
                for (size_t r = 0; r < Rank; ++r) {
                    if (static_cast<std::make_unsigned_t<std::common_type_t<index_type, OtherIndexType, int>>>(a.extent(r))
                        != static_cast<std::make_unsigned_t<std::common_type_t<index_type, OtherIndexType, int>>>(b.extent(r))) {
                        return false;
                    }
                }
                return true;
            }
        }

        // fwd-prod-of-extents(i), rev-prod-of-extents(i)
        constexpr size_t _forward_product(rank_type i) const noexcept {
            size_t p = 1;
            for (size_t k = 0; k < i; ++k) {
                p *= size_t(extent(k));
            }
            return p;
        }

        constexpr size_t _reverse_product(rank_type i) const noexcept {
            size_t p = 1;
            for (size_t k = i + 1; k < Rank; ++k) {
                p *= size_t(extent(k));
            }
            return p;
        }

    private:
        template<class A>
        constexpr void _set(const A& values) noexcept {
            const size_t n = std::size(values);
            if constexpr (RankDynamic != 0) {
                for (size_t d = 0; d < RankDynamic; ++d) {
                    const auto v = n == RankDynamic ? values[d] : values[DynamicInverse[d]];
                    assert(representable<index_type>(v) && "sgcl::extents: a negative extent or one the index type cannot hold");
                    _dynamic[d] = static_cast<index_type>(v);
                }
            }
            if (n != RankDynamic) {
                for (size_t r = 0; r < Rank; ++r) {
                    assert((Static[r] == dynamic_extent || size_t(values[r]) == Static[r]) && "sgcl::extents: a static extent differs");
                }
            }
        }

        // no dynamic extent, no byte: an empty member (std::array<T, 0> is not empty)
        struct NoExtents {
            constexpr index_type operator[](size_t) const noexcept { return 0; }
        };

        SGCL_NO_UNIQUE_ADDRESS std::conditional_t<RankDynamic == 0, NoExtents, std::array<index_type, RankDynamic>> _dynamic{};
    };

    // integral-constant-like ([span.syn])
    template<class T>
    concept IntegralConstantLike = requires {
        requires std::is_integral_v<decltype(T::value)>;
        requires !std::is_same_v<bool, std::remove_const_t<decltype(T::value)>>;
        requires std::convertible_to<T, decltype(T::value)>;
        requires std::equality_comparable_with<T, decltype(T::value)>;
        requires std::bool_constant<T() == T::value>::value;
        requires std::bool_constant<static_cast<decltype(T::value)>(T()) == T::value>::value;
    };

    // maybe-static-ext (C++26, P3029): an integral constant's value is a
    // static extent, any other integer a dynamic one
    template<class T>
    constexpr size_t maybe_static_extent() noexcept {
        if constexpr (IntegralConstantLike<T>) {
            return size_t(T::value);
        } else {
            return dynamic_extent;
        }
    }

    template<class T>
    inline constexpr size_t DynamicFor = maybe_static_extent<T>();

    template<size_t>
    inline constexpr size_t DynamicAt = dynamic_extent;

    template<class... Integrals>
    requires(std::is_convertible_v<Integrals, size_t> && ...)
    explicit extents(Integrals...) -> extents<size_t, DynamicFor<Integrals>...>;

    template<class IndexType, class Seq>
    struct Dextents;

    template<class IndexType, size_t... I>
    struct Dextents<IndexType, std::index_sequence<I...>> {
        using type = extents<IndexType, DynamicAt<I>...>;
    };

    template<class IndexType, size_t Rank>
    using dextents = typename Dextents<IndexType, std::make_index_sequence<Rank>>::type;

    template<class T>
    inline constexpr bool IsExtents = false;

    template<class IndexType, size_t... E>
    inline constexpr bool IsExtents<extents<IndexType, E...>> = true;

    struct layout_left {
        template<class Extents>
        class mapping;
    };

    struct layout_right {
        template<class Extents>
        class mapping;
    };

    struct layout_stride {
        template<class Extents>
        class mapping;
    };

    // layout-mapping-alike
    template<class M>
    concept LayoutMappingAlike = requires {
        requires IsExtents<typename M::extents_type>;
        { M::is_always_strided() } -> std::same_as<bool>;
        { M::is_always_exhaustive() } -> std::same_as<bool>;
        { M::is_always_unique() } -> std::same_as<bool>;
        std::bool_constant<M::is_always_strided()>::value;
        std::bool_constant<M::is_always_exhaustive()>::value;
        std::bool_constant<M::is_always_unique()>::value;
    };

    template<class Layout, class Mapping>
    inline constexpr bool IsMappingOf = std::is_same_v<typename Layout::template mapping<typename Mapping::extents_type>, Mapping>;

    // Whether the indices are a multidimensional index in e (the mappings'
    // precondition, asserted in Debug)
    template<class E, class... I>
    constexpr bool in_extents(const E& e, I... i) noexcept {
        size_t r = 0;
        return ((representable<typename E::index_type>(i) && static_cast<typename E::index_type>(i) < e.extent(r++)) && ... && true);
    }

    // The size of the index space e held by IndexType (the mappings'
    // Mandates for static extents)
    template<class E>
    constexpr bool static_size_fits() noexcept {
        if constexpr (E::rank_dynamic() != 0) {
            return true;
        } else {
            uint64_t p = 1;
            for (size_t r = 0; r < E::rank(); ++r) {
                if (__builtin_mul_overflow(p, uint64_t(E::static_extent(r)), &p)) {
                    return false;
                }
            }
            return p <= uint64_t(std::numeric_limits<typename E::index_type>::max());
        }
    }

    template<class Extents>
    class layout_left::mapping {
        static_assert(IsExtents<Extents>, "sgcl::layout_left::mapping: Extents is a specialization of extents");
        static_assert(static_size_fits<Extents>(), "sgcl::layout_left::mapping: the static size does not fit the index type");

    public:
        using extents_type = Extents;
        using index_type = typename extents_type::index_type;
        using size_type = typename extents_type::size_type;
        using rank_type = typename extents_type::rank_type;
        using layout_type = layout_left;

        constexpr mapping() noexcept = default;
        constexpr mapping(const mapping&) noexcept = default;

        constexpr mapping(const extents_type& e) noexcept
        : _extents(e) {
        }

        template<class OtherExtents>
        requires std::is_constructible_v<extents_type, OtherExtents>
        constexpr explicit(!std::is_convertible_v<OtherExtents, extents_type>) mapping(const mapping<OtherExtents>& other) noexcept
        : _extents(other.extents()) {
        }

        template<class OtherExtents>
        requires(extents_type::rank() <= 1 && std::is_constructible_v<extents_type, OtherExtents>)
        constexpr explicit(!std::is_convertible_v<OtherExtents, extents_type>) mapping(const layout_right::mapping<OtherExtents>& other) noexcept
        : _extents(other.extents()) {
        }

        template<class OtherExtents>
        requires std::is_constructible_v<extents_type, OtherExtents>
        constexpr explicit(extents_type::rank() > 0) mapping(const layout_stride::mapping<OtherExtents>& other)
        : _extents(other.extents()) {
            for (size_t r = 0; r < extents_type::rank(); ++r) {
                assert(size_t(other.stride(r)) == other.extents()._forward_product(r) && "sgcl::layout_left::mapping: the strides are not layout_left's");
            }
        }

        constexpr mapping& operator=(const mapping&) noexcept = default;

        constexpr const extents_type& extents() const noexcept { return _extents; }

        constexpr index_type required_span_size() const noexcept {
            return index_type(_extents._forward_product(extents_type::rank()));
        }

        template<class... Indices>
        requires(sizeof...(Indices) == extents_type::rank() && (IndexFrom<Indices, index_type> && ...))
        constexpr index_type operator()(Indices... i) const noexcept {
            assert(in_extents(_extents, static_cast<index_type>(i)...) && "sgcl::layout_left::mapping: an index out of the extents");
            return _apply(std::index_sequence_for<Indices...>(), static_cast<index_type>(i)...);
        }

        static constexpr bool is_always_unique() noexcept { return true; }
        static constexpr bool is_always_exhaustive() noexcept { return true; }
        static constexpr bool is_always_strided() noexcept { return true; }
        static constexpr bool is_unique() noexcept { return true; }
        static constexpr bool is_exhaustive() noexcept { return true; }
        static constexpr bool is_strided() noexcept { return true; }

        constexpr index_type stride(rank_type i) const noexcept requires(extents_type::rank() > 0) {
            assert(i < extents_type::rank() && "sgcl::layout_left::mapping::stride: not a rank index");
            return index_type(_extents._forward_product(i));
        }

        template<class OtherExtents>
        requires(extents_type::rank() == OtherExtents::rank())
        friend constexpr bool operator==(const mapping& x, const mapping<OtherExtents>& y) noexcept {
            return x.extents() == y.extents();
        }

    private:
        template<size_t... P, class... I>
        constexpr index_type _apply(std::index_sequence<P...>, I... i) const noexcept {
            if constexpr (sizeof...(P) == 0) {
                return 0;
            } else {
                return ((i * stride(P)) + ... + 0);
            }
        }

        SGCL_NO_UNIQUE_ADDRESS extents_type _extents{};
    };

    template<class Extents>
    class layout_right::mapping {
        static_assert(IsExtents<Extents>, "sgcl::layout_right::mapping: Extents is a specialization of extents");
        static_assert(static_size_fits<Extents>(), "sgcl::layout_right::mapping: the static size does not fit the index type");

    public:
        using extents_type = Extents;
        using index_type = typename extents_type::index_type;
        using size_type = typename extents_type::size_type;
        using rank_type = typename extents_type::rank_type;
        using layout_type = layout_right;

        constexpr mapping() noexcept = default;
        constexpr mapping(const mapping&) noexcept = default;

        constexpr mapping(const extents_type& e) noexcept
        : _extents(e) {
        }

        template<class OtherExtents>
        requires std::is_constructible_v<extents_type, OtherExtents>
        constexpr explicit(!std::is_convertible_v<OtherExtents, extents_type>) mapping(const mapping<OtherExtents>& other) noexcept
        : _extents(other.extents()) {
        }

        template<class OtherExtents>
        requires(extents_type::rank() <= 1 && std::is_constructible_v<extents_type, OtherExtents>)
        constexpr explicit(!std::is_convertible_v<OtherExtents, extents_type>) mapping(const layout_left::mapping<OtherExtents>& other) noexcept
        : _extents(other.extents()) {
        }

        template<class OtherExtents>
        requires std::is_constructible_v<extents_type, OtherExtents>
        constexpr explicit(extents_type::rank() > 0) mapping(const layout_stride::mapping<OtherExtents>& other) noexcept
        : _extents(other.extents()) {
            for (size_t r = 0; r < extents_type::rank(); ++r) {
                assert(size_t(other.stride(r)) == other.extents()._reverse_product(r) && "sgcl::layout_right::mapping: the strides are not layout_right's");
            }
        }

        constexpr mapping& operator=(const mapping&) noexcept = default;

        constexpr const extents_type& extents() const noexcept { return _extents; }

        constexpr index_type required_span_size() const noexcept {
            return index_type(_extents._forward_product(extents_type::rank()));
        }

        template<class... Indices>
        requires(sizeof...(Indices) == extents_type::rank() && (IndexFrom<Indices, index_type> && ...))
        constexpr index_type operator()(Indices... i) const noexcept {
            assert(in_extents(_extents, static_cast<index_type>(i)...) && "sgcl::layout_right::mapping: an index out of the extents");
            return _apply(std::index_sequence_for<Indices...>(), static_cast<index_type>(i)...);
        }

        static constexpr bool is_always_unique() noexcept { return true; }
        static constexpr bool is_always_exhaustive() noexcept { return true; }
        static constexpr bool is_always_strided() noexcept { return true; }
        static constexpr bool is_unique() noexcept { return true; }
        static constexpr bool is_exhaustive() noexcept { return true; }
        static constexpr bool is_strided() noexcept { return true; }

        constexpr index_type stride(rank_type i) const noexcept requires(extents_type::rank() > 0) {
            assert(i < extents_type::rank() && "sgcl::layout_right::mapping::stride: not a rank index");
            return index_type(_extents._reverse_product(i));
        }

        template<class OtherExtents>
        requires(extents_type::rank() == OtherExtents::rank())
        friend constexpr bool operator==(const mapping& x, const mapping<OtherExtents>& y) noexcept {
            return x.extents() == y.extents();
        }

    private:
        template<size_t... P, class... I>
        constexpr index_type _apply(std::index_sequence<P...>, I... i) const noexcept {
            if constexpr (sizeof...(P) == 0) {
                return 0;
            } else {
                return ((i * stride(P)) + ... + 0);
            }
        }

        SGCL_NO_UNIQUE_ADDRESS extents_type _extents{};
    };

    template<class Extents>
    class layout_stride::mapping {
        static_assert(IsExtents<Extents>, "sgcl::layout_stride::mapping: Extents is a specialization of extents");
        static_assert(static_size_fits<Extents>(), "sgcl::layout_stride::mapping: the static size does not fit the index type");

    public:
        using extents_type = Extents;
        using index_type = typename extents_type::index_type;
        using size_type = typename extents_type::size_type;
        using rank_type = typename extents_type::rank_type;
        using layout_type = layout_stride;

    private:
        static constexpr rank_type Rank = extents_type::rank();

    public:
        constexpr mapping() noexcept {
            if constexpr (Rank != 0) {
                const layout_right::mapping<extents_type> right;
                for (size_t d = 0; d < Rank; ++d) {
                    _strides[d] = right.stride(d);
                }
            }
        }

        constexpr mapping(const mapping&) noexcept = default;

        template<class OtherIndexType>
        requires IndexFrom<const OtherIndexType&, index_type>
        constexpr mapping(const extents_type& e, std::span<OtherIndexType, Rank> s) noexcept
        : _extents(e) {
            for (size_t d = 0; d < Rank; ++d) {
                assert(s[d] > 0 && "sgcl::layout_stride::mapping: a stride not above zero");
                _strides[d] = static_cast<index_type>(std::as_const(s[d]));
            }
        }

        template<class OtherIndexType>
        requires IndexFrom<const OtherIndexType&, index_type>
        constexpr mapping(const extents_type& e, const std::array<OtherIndexType, Rank>& s) noexcept
        : _extents(e) {
            for (size_t d = 0; d < Rank; ++d) {
                assert(s[d] > 0 && "sgcl::layout_stride::mapping: a stride not above zero");
                _strides[d] = static_cast<index_type>(s[d]);
            }
        }

        template<class StridedLayoutMapping>
        requires(LayoutMappingAlike<StridedLayoutMapping> && std::is_constructible_v<extents_type, typename StridedLayoutMapping::extents_type>
                 && StridedLayoutMapping::is_always_unique() && StridedLayoutMapping::is_always_strided())
        constexpr explicit(!(std::is_convertible_v<typename StridedLayoutMapping::extents_type, extents_type>
                             && (IsMappingOf<layout_left, StridedLayoutMapping> || IsMappingOf<layout_right, StridedLayoutMapping>
                                 || IsMappingOf<layout_stride, StridedLayoutMapping>)))
            mapping(const StridedLayoutMapping& other) noexcept
        : _extents(other.extents()) {
            if constexpr (Rank != 0) {
                for (size_t d = 0; d < Rank; ++d) {
                    _strides[d] = static_cast<index_type>(other.stride(d));
                }
            }
        }

        constexpr mapping& operator=(const mapping&) noexcept = default;

        constexpr const extents_type& extents() const noexcept { return _extents; }

        constexpr std::array<index_type, Rank> strides() const noexcept { return _strides; }

        // REQUIRED-SPAN-SIZE(extents(), strides)
        constexpr index_type required_span_size() const noexcept {
            if constexpr (Rank == 0) {
                return 1;
            } else {
                index_type sum = 1;
                for (size_t r = 0; r < Rank; ++r) {
                    if (_extents.extent(r) == 0) {
                        return 0;
                    }
                    sum += (_extents.extent(r) - 1) * _strides[r];
                }
                return sum;
            }
        }

        template<class... Indices>
        requires(sizeof...(Indices) == Rank && (IndexFrom<Indices, index_type> && ...))
        constexpr index_type operator()(Indices... i) const noexcept {
            assert(in_extents(_extents, static_cast<index_type>(i)...) && "sgcl::layout_stride::mapping: an index out of the extents");
            return _apply(std::index_sequence_for<Indices...>(), static_cast<index_type>(i)...);
        }

        static constexpr bool is_always_unique() noexcept { return true; }
        static constexpr bool is_always_exhaustive() noexcept { return false; }
        static constexpr bool is_always_strided() noexcept { return true; }
        static constexpr bool is_unique() noexcept { return true; }
        static constexpr bool is_strided() noexcept { return true; }

        // Whether every offset below required_span_size() is some index's:
        // with unique offsets (a precondition of the strides), when the span
        // is exactly the size of the index space. C++23's wording asked for
        // an order of the dimensions with strides 1, e0, e0 e1, ..., which
        // said no for an empty space and for dimensions of extent 1 with any
        // stride; this is the definition of [mdspan.layout.reqmts] itself,
        // as libc++ 23 answers (to verify against C++26's final wording)
        constexpr bool is_exhaustive() const noexcept {
            if constexpr (Rank == 0) {
                return true;
            } else {
                return size_t(required_span_size()) == _extents._forward_product(Rank);
            }
        }

        constexpr index_type stride(rank_type i) const noexcept {
            assert(i < Rank && "sgcl::layout_stride::mapping::stride: not a rank index");
            return _strides[i];
        }

        template<class OtherMapping>
        requires(LayoutMappingAlike<OtherMapping> && OtherMapping::extents_type::rank() == Rank && OtherMapping::is_always_strided())
        friend constexpr bool operator==(const mapping& x, const OtherMapping& y) noexcept {
            if (!(x.extents() == y.extents())) {
                return false;
            }
            // OFFSET(y) == 0
            if constexpr (Rank == 0) {
                if (y() != 0) {
                    return false;
                }
            } else {
                bool empty = false;
                for (size_t r = 0; r < Rank; ++r) {
                    empty = empty || y.extents().extent(r) == 0;
                }
                if (!empty && _zero_offset(y, std::make_index_sequence<Rank>()) != 0) {
                    return false;
                }
                for (size_t r = 0; r < Rank; ++r) {
                    if (x.stride(r) != y.stride(r)) {
                        return false;
                    }
                }
            }
            return true;
        }

    private:
        template<class M, size_t... P>
        static constexpr auto _zero_offset(const M& m, std::index_sequence<P...>) noexcept {
            return m(((void)P, typename M::index_type(0))...);
        }

        template<size_t... P, class... I>
        constexpr index_type _apply(std::index_sequence<P...>, I... i) const noexcept {
            if constexpr (sizeof...(P) == 0) {
                return 0;
            } else {
                return ((i * _strides[P]) + ... + 0);
            }
        }

        SGCL_NO_UNIQUE_ADDRESS extents_type _extents{};
        SGCL_NO_UNIQUE_ADDRESS std::array<index_type, Rank> _strides{};
    };

    template<class ElementType>
    struct default_accessor {
        static_assert(!std::is_array_v<ElementType> && !std::is_abstract_v<ElementType>,
                      "sgcl::default_accessor: ElementType is a complete object type, not an array or an abstract class");

        using offset_policy = default_accessor;
        using element_type = ElementType;
        using reference = ElementType&;
        using data_handle_type = ElementType*;

        constexpr default_accessor() noexcept = default;

        template<class OtherElementType>
        requires std::is_convertible_v<OtherElementType (*)[], element_type (*)[]>
        constexpr default_accessor(default_accessor<OtherElementType>) noexcept {
        }

        constexpr reference access(data_handle_type p, size_t i) const noexcept {
            return p[i];
        }

        constexpr data_handle_type offset(data_handle_type p, size_t i) const noexcept {
            return p + i;
        }
    };

    template<class ElementType, class Extents, class LayoutPolicy = layout_right, class AccessorPolicy = default_accessor<ElementType>>
    class mdspan {
        static_assert(!std::is_array_v<ElementType> && !std::is_abstract_v<ElementType>,
                      "sgcl::mdspan: ElementType is a complete object type, not an array or an abstract class");
        static_assert(IsExtents<Extents>, "sgcl::mdspan: Extents is a specialization of extents");
        static_assert(std::is_same_v<ElementType, typename AccessorPolicy::element_type>,
                      "sgcl::mdspan: ElementType is the accessor's element_type");

    public:
        using extents_type = Extents;
        using layout_type = LayoutPolicy;
        using accessor_type = AccessorPolicy;
        using mapping_type = typename layout_type::template mapping<extents_type>;
        using element_type = ElementType;
        using value_type = std::remove_cv_t<element_type>;
        using index_type = typename extents_type::index_type;
        using size_type = typename extents_type::size_type;
        using rank_type = typename extents_type::rank_type;
        using data_handle_type = typename accessor_type::data_handle_type;
        using reference = typename accessor_type::reference;

        static constexpr rank_type rank() noexcept { return extents_type::rank(); }
        static constexpr rank_type rank_dynamic() noexcept { return extents_type::rank_dynamic(); }
        static constexpr size_t static_extent(rank_type r) noexcept { return extents_type::static_extent(r); }
        constexpr index_type extent(rank_type r) const noexcept { return extents().extent(r); }

        constexpr mdspan() requires(rank_dynamic() > 0 && std::is_default_constructible_v<data_handle_type> && std::is_default_constructible_v<mapping_type>
                                    && std::is_default_constructible_v<accessor_type>)
        : _acc()
        , _map()
        , _ptr() {
        }

        constexpr mdspan(const mdspan&) = default;
        constexpr mdspan(mdspan&&) = default;

        template<class... OtherIndexTypes>
        requires((IndexFrom<OtherIndexTypes, index_type> && ...) && (sizeof...(OtherIndexTypes) == rank() || sizeof...(OtherIndexTypes) == rank_dynamic())
                 && std::is_constructible_v<mapping_type, extents_type> && std::is_default_constructible_v<accessor_type>)
        constexpr explicit mdspan(data_handle_type p, OtherIndexTypes... exts)
        : _acc()
        , _map(extents_type(static_cast<index_type>(std::move(exts))...))
        , _ptr(std::move(p)) {
        }

        template<class OtherIndexType, size_t N>
        requires(IndexFrom<const OtherIndexType&, index_type> && (N == rank() || N == rank_dynamic())
                 && std::is_constructible_v<mapping_type, extents_type> && std::is_default_constructible_v<accessor_type>)
        constexpr explicit(N != rank_dynamic()) mdspan(data_handle_type p, std::span<OtherIndexType, N> exts)
        : _acc()
        , _map(extents_type(exts))
        , _ptr(std::move(p)) {
        }

        template<class OtherIndexType, size_t N>
        requires(IndexFrom<const OtherIndexType&, index_type> && (N == rank() || N == rank_dynamic())
                 && std::is_constructible_v<mapping_type, extents_type> && std::is_default_constructible_v<accessor_type>)
        constexpr explicit(N != rank_dynamic()) mdspan(data_handle_type p, const std::array<OtherIndexType, N>& exts)
        : _acc()
        , _map(extents_type(exts))
        , _ptr(std::move(p)) {
        }

        constexpr mdspan(data_handle_type p, const extents_type& ext)
        requires(std::is_constructible_v<mapping_type, const extents_type&> && std::is_default_constructible_v<accessor_type>)
        : _acc()
        , _map(ext)
        , _ptr(std::move(p)) {
        }

        constexpr mdspan(data_handle_type p, const mapping_type& m) requires std::is_default_constructible_v<accessor_type>
        : _acc()
        , _map(m)
        , _ptr(std::move(p)) {
        }

        constexpr mdspan(data_handle_type p, const mapping_type& m, const accessor_type& a)
        : _acc(a)
        , _map(m)
        , _ptr(std::move(p)) {
        }

        template<class OtherElementType, class OtherExtents, class OtherLayoutPolicy, class OtherAccessor>
        requires(std::is_constructible_v<mapping_type, const typename OtherLayoutPolicy::template mapping<OtherExtents>&>
                 && std::is_constructible_v<accessor_type, const OtherAccessor&>)
        constexpr explicit(!std::is_convertible_v<const typename OtherLayoutPolicy::template mapping<OtherExtents>&, mapping_type>
                           || !std::is_convertible_v<const OtherAccessor&, accessor_type>)
            mdspan(const mdspan<OtherElementType, OtherExtents, OtherLayoutPolicy, OtherAccessor>& other)
        : _acc(other.accessor())
        , _map(other.mapping())
        , _ptr(other.data_handle()) {
            static_assert(std::is_constructible_v<data_handle_type, const typename OtherAccessor::data_handle_type&>,
                          "sgcl::mdspan: the other's data handle does not convert");
            static_assert(std::is_constructible_v<extents_type, OtherExtents>, "sgcl::mdspan: the other's extents do not convert");
        }

        constexpr mdspan& operator=(const mdspan&) = default;
        constexpr mdspan& operator=(mdspan&&) = default;

#if defined(__cpp_multidimensional_subscript)
        template<class... OtherIndexTypes>
        requires((IndexFrom<OtherIndexTypes, index_type> && ...) && sizeof...(OtherIndexTypes) == rank())
        constexpr reference operator[](OtherIndexTypes... indices) const {
            return _acc.access(_ptr, size_t(_map(static_cast<index_type>(std::move(indices))...)));
        }
#else
        // C++20 has no operator[] of several arguments; one of rank 1 is the
        // standard's form with one index
        template<class OtherIndexType>
        requires(IndexFrom<OtherIndexType, index_type> && rank() == 1)
        constexpr reference operator[](OtherIndexType index) const {
            return _acc.access(_ptr, size_t(_map(static_cast<index_type>(std::move(index)))));
        }
#endif

        template<class OtherIndexType>
        requires IndexFrom<const OtherIndexType&, index_type>
        constexpr reference operator[](std::span<OtherIndexType, rank()> indices) const {
            return _index(indices, std::make_index_sequence<rank()>());
        }

        template<class OtherIndexType>
        requires IndexFrom<const OtherIndexType&, index_type>
        constexpr reference operator[](const std::array<OtherIndexType, rank()>& indices) const {
            return _index(indices, std::make_index_sequence<rank()>());
        }

        constexpr size_type size() const noexcept {
            return size_type(extents()._forward_product(rank()));
        }

        [[nodiscard]] constexpr bool empty() const noexcept {
            for (size_t r = 0; r < rank(); ++r) {
                if (extent(r) == 0) {
                    return true;
                }
            }
            return false;
        }

        friend constexpr void swap(mdspan& x, mdspan& y) noexcept {
            using std::swap;
            swap(x._ptr, y._ptr);
            swap(x._map, y._map);
            swap(x._acc, y._acc);
        }

        constexpr const extents_type& extents() const noexcept { return _map.extents(); }
        constexpr const data_handle_type& data_handle() const noexcept { return _ptr; }
        constexpr const mapping_type& mapping() const noexcept { return _map; }
        constexpr const accessor_type& accessor() const noexcept { return _acc; }

        static constexpr bool is_always_unique() { return mapping_type::is_always_unique(); }
        static constexpr bool is_always_exhaustive() { return mapping_type::is_always_exhaustive(); }
        static constexpr bool is_always_strided() { return mapping_type::is_always_strided(); }

        constexpr bool is_unique() const { return _map.is_unique(); }
        constexpr bool is_exhaustive() const { return _map.is_exhaustive(); }
        constexpr bool is_strided() const { return _map.is_strided(); }
        constexpr index_type stride(rank_type r) const { return _map.stride(r); }

    private:
        template<class A, size_t... P>
        constexpr reference _index(const A& indices, std::index_sequence<P...>) const {
            return _acc.access(_ptr, size_t(_map(static_cast<index_type>(std::as_const(indices[P]))...)));
        }

        SGCL_NO_UNIQUE_ADDRESS accessor_type _acc;
        SGCL_NO_UNIQUE_ADDRESS mapping_type _map;
        SGCL_NO_UNIQUE_ADDRESS data_handle_type _ptr;
    };

    template<class CArray>
    requires(std::is_array_v<CArray> && std::rank_v<CArray> == 1)
    mdspan(CArray&) -> mdspan<std::remove_all_extents_t<CArray>, extents<size_t, std::extent_v<CArray, 0>>>;

    template<class Pointer>
    requires(std::is_pointer_v<std::remove_reference_t<Pointer>>)
    mdspan(Pointer&&) -> mdspan<std::remove_pointer_t<std::remove_reference_t<Pointer>>, extents<size_t>>;

    template<class ElementType, class... Integrals>
    requires((std::is_convertible_v<Integrals, size_t> && ...) && sizeof...(Integrals) > 0)
    explicit mdspan(ElementType*, Integrals...) -> mdspan<ElementType, extents<size_t, DynamicFor<Integrals>...>>;

    template<class ElementType, class OtherIndexType, size_t N>
    mdspan(ElementType*, std::span<OtherIndexType, N>) -> mdspan<ElementType, dextents<size_t, N>>;

    template<class ElementType, class OtherIndexType, size_t N>
    mdspan(ElementType*, const std::array<OtherIndexType, N>&) -> mdspan<ElementType, dextents<size_t, N>>;

    template<class ElementType, class IndexType, size_t... ExtentsPack>
    mdspan(ElementType*, const extents<IndexType, ExtentsPack...>&) -> mdspan<ElementType, extents<IndexType, ExtentsPack...>>;

    template<class ElementType, class MappingType>
    mdspan(ElementType*, const MappingType&) -> mdspan<ElementType, typename MappingType::extents_type, typename MappingType::layout_type>;

    template<class MappingType, class AccessorType>
    mdspan(const typename AccessorType::data_handle_type&, const MappingType&, const AccessorType&)
        -> mdspan<typename AccessorType::element_type, typename MappingType::extents_type, typename MappingType::layout_type, AccessorType>;
}
