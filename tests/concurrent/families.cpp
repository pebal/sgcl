//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent: the families of the module (DESIGN 652, 734, 795, MIXINS.md
// §9): every member lists its tag and meets the contract, with and without
// the kind; the implied families hold (a ring is a queue, a map read by its
// key an associative container); a class outside the family does not, nor a
// look-alike of the program's with the contract and no line, nor a liar with
// the line and not the contract; a class of the program with the line and
// the contract is a member, with or without a provider, and so is a class
// derived from a member; the queues are not core's adapters (pop waits and
// returns the element here), the maps and sets not core's ranges or lookup;
// the weak containers are core's family; the members keep their size; every
// operation of each family is called through the family's form on every
// member and on the minimal classes; and the methods the providers carry
// answer what the classes' own answered: try_push of a ring as its
// try_emplace, empty() and full() of a ring by its size and capacity,
// value_or of a map by its find, by the key type and by a transparent key,
// with the noexcept the classes declared.
#include <tests/types.h>

#include <sgcl/concurrent/concurrent.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
    namespace cf = sgcl::concurrent::family;
    using sgcl::req::declares;
    using sgcl::concurrent::bloom_filter;
    using sgcl::concurrent::bounded_queue;
    using sgcl::concurrent::count_min_sketch;
    using sgcl::concurrent::hyperloglog;
    using sgcl::concurrent::spsc_queue;

    template<class T> using cqueue = sgcl::concurrent::queue<T>;
    template<class T> using cstack = sgcl::concurrent::stack<T>;
    template<class T> using cpriority = sgcl::concurrent::priority_queue<T>;
    template<class K, class T> using cmap = sgcl::concurrent::map<K, T>;
    template<class K, class T> using csorted_map = sgcl::concurrent::sorted_map<K, T>;
    template<class K> using cset = sgcl::concurrent::set<K>;
    template<class K> using csorted_set = sgcl::concurrent::sorted_set<K>;

    struct Node {
        explicit Node(int v) noexcept : value(v) {}
        int value;
    };

    // An element whose copy throws (once armed), its move does not
    struct CopyThrows {
        explicit CopyThrows(int v) noexcept : value(v) {}
        CopyThrows(const CopyThrows& other) : value(other.value) {
            if (armed) {
                throw std::runtime_error("copy");
            }
        }
        CopyThrows(CopyThrows&&) noexcept = default;
        CopyThrows& operator=(const CopyThrows&) = default;
        CopyThrows& operator=(CopyThrows&&) noexcept = default;
        int value;
        inline static bool armed = false;
    };

    // ---------------------------------------------------------------- the program's classes
    // A queue of the program's: the line and the contract, no provider (one
    // thread at a time)
    class MinQueue {
    public:
        using families = sgcl::families<cf::queue<int>>;
        using value_type = int;
        using size_type = size_t;

        void push(const int& v) { _q.push_back(v); }
        int pop() { int v = _q.front(); _q.pop_front(); return v; }
        sgcl::optional<int> try_pop() { if (_q.empty()) { return sgcl::nullopt; } return pop(); }
        bool empty() const noexcept { return _q.empty(); }
        size_type size() const noexcept { return _q.size(); }

    private:
        std::deque<int> _q;
    };

    // A ring of the program's: the line, the contract, and what
    // concurrent::mixin::bounded_queue derives (try_push, empty, full) from
    // its try_emplace, capacity and size
    class MinRing
    : public sgcl::concurrent::mixin::bounded_queue<MinRing> {
    public:
        using families = sgcl::families<cf::bounded_queue<int>>;
        using value_type = int;
        using size_type = size_t;

        explicit MinRing(size_type capacity) : _capacity(capacity) {}

        bool try_emplace(const int& v) { if (_q.size() == _capacity) { return false; } _q.push_back(v); return true; }
        size_type capacity() const noexcept { return _capacity; }
        size_type size() const noexcept { return _q.size(); }
        void push(const int& v) { (void)try_emplace(v); }
        int pop() { int v = _q.front(); _q.pop_front(); return v; }
        sgcl::optional<int> try_pop() { if (_q.empty()) { return sgcl::nullopt; } return pop(); }

    private:
        std::deque<int> _q;
        size_type _capacity;
    };

    // A map of the program's: the line, the contract, and value_or from
    // concurrent::mixin::lookup over its find and end
    class MinMap
    : public sgcl::concurrent::mixin::lookup<MinMap> {
        using Map = std::map<int, int>;

    public:
        using families = sgcl::families<cf::lookup<std::pair<const int, int>>>;
        using key_type = int;
        using mapped_type = int;
        using value_type = std::pair<const int, int>;
        using size_type = size_t;
        using iterator = Map::iterator;
        using const_iterator = Map::const_iterator;

        const_iterator begin() const noexcept { return _m.begin(); }
        const_iterator end() const noexcept { return _m.end(); }
        const_iterator find(const int& k) const { return _m.find(k); }
        bool contains(const int& k) const { return _m.count(k) != 0; }
        size_type count(const int& k) const { return _m.count(k); }
        sgcl::pair<iterator, bool> insert(const value_type& v) { return _m.insert(v); }
        sgcl::pair<iterator, bool> emplace(const value_type& v) { return _m.emplace(v); }
        sgcl::pair<iterator, bool> try_emplace(const int& k, const int& x) { return _m.try_emplace(k, x); }
        size_type erase(const int& k) { return _m.erase(k); }
        iterator erase(const_iterator it) { return _m.erase(it); }
        void clear() noexcept { _m.clear(); }
        size_type size() const noexcept { return _m.size(); }
        bool empty() const noexcept { return _m.empty(); }

    private:
        Map _m;
    };

    // A sketch of the program's: the line and the contract, a count of what
    // was added, the count's eight bytes as its format
    class MinSketch {
    public:
        using families = sgcl::families<cf::sketch>;

        void add(uint64_t) noexcept { ++_n; }
        void add(std::string_view) noexcept { ++_n; }
        void add(sgcl::span<const sgcl::byte>) noexcept { ++_n; }
        void merge(const MinSketch& other) noexcept { _n += other._n; }
        void clear() noexcept { _n = 0; }
        MinSketch clone() const noexcept { return *this; }

        sgcl::vector<sgcl::byte> to_bytes() const {
            sgcl::vector<sgcl::byte> out(8);
            for (size_t i = 0; i < 8; ++i) {
                out[i] = sgcl::byte(_n >> (8 * i));
            }
            return out;
        }

        static sgcl::expected<MinSketch, sgcl::concurrent::error> from_bytes(const sgcl::slice<const sgcl::byte>& bytes) {
            if (bytes.size() != 8) {
                return sgcl::unexpected(sgcl::concurrent::error("MinSketch: eight bytes", bytes.size()));
            }
            MinSketch s;
            for (size_t i = 0; i < 8; ++i) {
                s._n |= uint64_t(bytes[i]) << (8 * i);
            }
            return s;
        }

    private:
        uint64_t _n = 0;
    };

    // Classes of the program's with the contract of a family, which do not
    // list it: refused by the line alone
    struct LookAlikeQueue {
        using value_type = int;
        using size_type = size_t;
        void push(const int&) noexcept;
        int pop() noexcept;
        sgcl::optional<int> try_pop() noexcept;
        bool empty() const noexcept;
        size_type size() const noexcept;
    };

    struct LookAlikeRing : LookAlikeQueue {
        bool try_emplace(const int&) noexcept;
        bool try_push(const int&) noexcept;
        size_type capacity() const noexcept;
        bool full() const noexcept;
    };

    struct LookAlikeSketch {
        void add(uint64_t) noexcept;
        void add(std::string_view) noexcept;
        void add(sgcl::span<const sgcl::byte>) noexcept;
        void merge(const LookAlikeSketch&);
        void clear() noexcept;
        LookAlikeSketch clone() const;
        sgcl::vector<sgcl::byte> to_bytes() const;
        static sgcl::expected<LookAlikeSketch, sgcl::concurrent::error> from_bytes(const sgcl::slice<const sgcl::byte>&) noexcept;
    };

    // A sketch with the line whose bytes come only as a slice, the form the
    // contract asked before DESIGN 1008: refused, a span does not convert to
    // a slice (a slice holds its owner, a span has none)
    struct SliceOnlySketch {
        using families = sgcl::families<cf::sketch>;
        void add(uint64_t) noexcept;
        void add(std::string_view) noexcept;
        void add(const sgcl::slice<const sgcl::byte>&) noexcept;
        void merge(const SliceOnlySketch&);
        void clear() noexcept;
        SliceOnlySketch clone() const;
        sgcl::vector<sgcl::byte> to_bytes() const;
        static sgcl::expected<SliceOnlySketch, sgcl::concurrent::error> from_bytes(const sgcl::slice<const sgcl::byte>&) noexcept;
    };

    // A class with the line and not the contract: no try_pop
    struct LiarQueue {
        using families = sgcl::families<cf::queue<int>>;
        using value_type = int;
        using size_type = size_t;
        void push(const int&) noexcept;
        int pop() noexcept;
        bool empty() const noexcept;
        size_type size() const noexcept;
    };

    // Classes derived from members: the line is inherited
    struct DerivedQueue : cqueue<int> {};
    struct DerivedRing : MinRing {
        DerivedRing() : MinRing(2) {}
    };

    // ---------------------------------------------------------------- membership
    // The queues, with the kind and without it, as a parameter sees them
    static_assert(declares<cqueue<int>, cf::queue<int>>);
    static_assert(declares<cqueue<std::string>, cf::queue<std::string>>);
    static_assert(declares<cstack<int>, cf::queue<int>>);
    static_assert(declares<cpriority<int>, cf::queue<int>>);
    static_assert(declares<bounded_queue<int>, cf::queue<int>>);   // implied by bounded_queue
    static_assert(declares<spsc_queue<int>, cf::queue<int>>);
    static_assert(declares<cqueue<int>, cf::queue<>>);
    static_assert(declares<cstack<int>, cf::queue<>>);
    static_assert(declares<cpriority<int>, cf::queue<>>);
    static_assert(declares<bounded_queue<int>, cf::queue<>>);
    static_assert(declares<spsc_queue<int>, cf::queue<>>);
    static_assert(declares<cqueue<std::string>&, cf::queue<>>);
    static_assert(declares<const cstack<int>&, cf::queue<int>>);

    // The rings
    static_assert(declares<bounded_queue<int>, cf::bounded_queue<int>>);
    static_assert(declares<spsc_queue<std::string>, cf::bounded_queue<std::string>>);
    static_assert(declares<bounded_queue<int>, cf::bounded_queue<>>);
    static_assert(declares<const spsc_queue<int>&, cf::bounded_queue<>>);

    // The maps and sets: kinded by the element, pair<const Key, T> or Key
    static_assert(declares<cmap<int, int>, cf::lookup<std::pair<const int, int>>>);
    static_assert(declares<csorted_map<int, int>, cf::lookup<std::pair<const int, int>>>);
    static_assert(declares<cmap<int, int>, cf::lookup<>>);
    static_assert(declares<const csorted_map<std::string, int>&, cf::lookup<>>);
    static_assert(declares<cmap<int, int>, cf::associative<std::pair<const int, int>>>);   // implied by lookup
    static_assert(declares<csorted_map<int, int>, cf::associative<>>);
    static_assert(declares<cset<int>, cf::associative<int>>);
    static_assert(declares<csorted_set<int>, cf::associative<int>>);
    static_assert(declares<cset<int>&, cf::associative<>>);
    static_assert(declares<const csorted_set<std::string>&, cf::associative<std::string>>);

    // The sketches: no kind
    static_assert(declares<bloom_filter, cf::sketch>);
    static_assert(declares<count_min_sketch, cf::sketch>);
    static_assert(declares<hyperloglog, cf::sketch>);
    static_assert(declares<const hyperloglog&, cf::sketch>);

    // The program's classes with the line and the contract, with a provider
    // or without, and the classes derived from members
    static_assert(declares<MinQueue, cf::queue<int>>);
    static_assert(declares<MinRing, cf::bounded_queue<int>> && declares<MinRing, cf::queue<int>>);
    static_assert(declares<MinMap, cf::lookup<>> && declares<MinMap, cf::associative<std::pair<const int, int>>>);
    static_assert(declares<MinSketch, cf::sketch>);
    static_assert(declares<DerivedQueue, cf::queue<int>>);
    static_assert(declares<DerivedRing, cf::bounded_queue<int>>);

    // ---------------------------------------------------------------- negations
    // The wrong kind
    static_assert(!declares<cqueue<int>, cf::queue<long>>);
    static_assert(!declares<spsc_queue<int>, cf::bounded_queue<std::string>>);
    static_assert(!declares<cmap<int, int>, cf::associative<int>>);   // a map's element is the pair
    static_assert(!declares<cset<int>, cf::associative<long>>);

    // Core's adapters: pop removes the next element, returns nothing and
    // never waits; and the concurrent queues are not core's adapters
    static_assert(!declares<sgcl::queue<int>, cf::queue<>>);
    static_assert(!declares<sgcl::stack<int>, cf::queue<>>);
    static_assert(!declares<sgcl::priority_queue<int>, cf::queue<>>);
    static_assert(!declares<cqueue<int>, sgcl::family::container_adapter<>>);
    static_assert(!declares<bounded_queue<int>, sgcl::family::container_adapter<>>);

    // Not a queue, not a ring, not a map read by its key
    static_assert(!declares<cmap<int, int>, cf::queue<>>);
    static_assert(!declares<cqueue<int>, cf::bounded_queue<>>);   // unbounded
    static_assert(!declares<cstack<int>, cf::bounded_queue<>>);
    static_assert(!declares<cpriority<int>, cf::bounded_queue<>>);
    static_assert(!declares<MinQueue, cf::bounded_queue<>>);
    static_assert(!declares<cset<int>, cf::lookup<>>);           // a set has no value under a key
    static_assert(!declares<csorted_set<int>, cf::lookup<>>);
    static_assert(!declares<cqueue<int>, cf::associative<>>);
    static_assert(!declares<bloom_filter, cf::associative<>>);

    // The module's other classes and core's containers
    static_assert(!declares<sgcl::map<int, int>, cf::associative<>>);   // core's: a range of the library
    static_assert(!declares<sgcl::map<int, int>, cf::lookup<>>);        // core's lookup, with try_get into the map
    static_assert(!declares<sgcl::concurrent::weak_map<Node, int>, cf::associative<>>);
    static_assert(!declares<sgcl::concurrent::cache<int, int>, cf::associative<>>);
    static_assert(!declares<sgcl::concurrent::cache<int, int>, cf::lookup<>>);
    static_assert(!declares<sgcl::concurrent::intern<int>, cf::associative<>>);
    static_assert(!declares<sgcl::concurrent::counter, cf::sketch>);
    static_assert(!declares<sgcl::concurrent::copy_on_write<int>, cf::sketch>);
    static_assert(!declares<sgcl::concurrent::copy_on_write<int>, cf::associative<>>);

    // The contract without the line, and the line without the contract
    static_assert(cf::queue<>::contract<LookAlikeQueue> && !declares<LookAlikeQueue, cf::queue<>>);
    static_assert(cf::bounded_queue<>::contract<LookAlikeRing> && !declares<LookAlikeRing, cf::bounded_queue<>>);
    static_assert(cf::sketch::contract<LookAlikeSketch> && !declares<LookAlikeSketch, cf::sketch>);
    static_assert(!cf::sketch::contract<SliceOnlySketch> && !declares<SliceOnlySketch, cf::sketch>);
    static_assert(!std::is_convertible_v<sgcl::span<const sgcl::byte>, sgcl::slice<const sgcl::byte>>);
    static_assert(!cf::queue<>::contract<LiarQueue> && !declares<LiarQueue, cf::queue<int>>);

    // The maps and sets are deliberately not core's enumerable or lookup
    // (DESIGN 652, 795): their walk is weakly consistent (core's algorithms
    // over enumerable would answer about a state that never was), begin()
    // and empty() of the hash ones are not constant after erasures (core's
    // enumerable promises them constant), and core's lookup provider gives
    // a pointer into the map, which another thread's erase leaves keeping
    // nothing. They stay std::ranges::forward_range (ranges.cpp)
    static_assert(!declares<cmap<int, int>, sgcl::family::lookup<>>);
    static_assert(!declares<csorted_map<int, int>, sgcl::family::lookup<>>);
    static_assert(!declares<cmap<int, int>, sgcl::family::enumerable<>>);
    static_assert(!declares<cset<int>, sgcl::family::enumerable<>>);
    static_assert(!declares<csorted_set<int>, sgcl::family::enumerable<>>);

    // The weak containers: core's family
    static_assert(declares<sgcl::concurrent::weak_map<Node, int>, sgcl::family::weak_container<>>);
    static_assert(declares<sgcl::concurrent::weak_set<Node>, sgcl::family::weak_container<>>);
    static_assert(!declares<sgcl::concurrent::intern<int>, sgcl::family::weak_container<>>);   // a pool of values, not of objects
    static_assert(!declares<cmap<int, int>, sgcl::family::weak_container<>>);
    static_assert(!declares<sgcl::concurrent::weak_map<Node, int>, sgcl::family::enumerable<>>);

    // No base costs anything: a sketch is one word, a structure the size of
    // what it holds
    static_assert(sizeof(bloom_filter) == sizeof(void*));
    static_assert(sizeof(count_min_sketch) == sizeof(void*));
    static_assert(sizeof(hyperloglog) == sizeof(void*));
    static_assert(sizeof(cstack<int>) == 2 * sizeof(void*));   // the head and the count of waiters, padded
    static_assert(sizeof(cmap<int, int>) == sizeof(sgcl::concurrent::detail::SplitList<sgcl::concurrent::detail::ConcurrentMapTraits<int, int, std::hash<int>, std::equal_to<int>>>));
    static_assert(sizeof(csorted_set<int>) == sizeof(sgcl::concurrent::detail::SkipList<sgcl::concurrent::detail::ConcurrentSortedSetTraits<int, std::less<int>>>));

    // The forms the providers carry: noexcept as the classes declared them
    static_assert(noexcept(std::declval<bounded_queue<int>&>().try_push(1)));
    static_assert(noexcept(std::declval<spsc_queue<int>&>().try_push(std::declval<const int&>())));
    static_assert(!noexcept(std::declval<bounded_queue<CopyThrows>&>().try_push(std::declval<const CopyThrows&>())));
    static_assert(noexcept(std::declval<bounded_queue<CopyThrows>&>().try_push(std::declval<CopyThrows&&>())));
    static_assert(noexcept(std::declval<const spsc_queue<std::string>&>().empty()));
    static_assert(noexcept(std::declval<const bounded_queue<std::string>&>().full()));
    static_assert(std::is_same_v<decltype(std::declval<bounded_queue<int>&>().try_push(1)), bool>);
    static_assert(noexcept(std::declval<const cmap<int, int>&>().value_or(1, 2)));
    static_assert(!noexcept(std::declval<const cmap<int, CopyThrows>&>().value_or(1, std::declval<const CopyThrows&>())));
    static_assert(std::is_same_v<decltype(std::declval<const csorted_map<std::string, long>&>().value_or("a", 2)), long>);

    // ---------------------------------------------------------------- the providers in the form of MIXINS §6
    namespace cm = sgcl::concurrent::mixin;

    // Empty, a public noexcept default constructor, no copy from outside (a
    // provider is never taken by value), declaring nothing
    static_assert(std::is_empty_v<cm::bounded_queue<bounded_queue<int>>> && std::is_empty_v<cm::lookup<cmap<int, int>>>);
    static_assert(std::is_nothrow_default_constructible_v<cm::bounded_queue<MinRing>>);
    static_assert(std::is_nothrow_default_constructible_v<cm::lookup<MinMap>>);
    static_assert(!std::is_copy_constructible_v<cm::bounded_queue<MinRing>> && !std::is_copy_assignable_v<cm::bounded_queue<MinRing>>);
    static_assert(!std::is_copy_constructible_v<cm::lookup<MinMap>> && !std::is_copy_assignable_v<cm::lookup<MinMap>>);
    static_assert(!sgcl::detail::ListsFamilies<cm::bounded_queue<MinRing>> && !sgcl::detail::ListsFamilies<cm::lookup<MinMap>>);

    // A ring of the program's whose default constructor is `= default`: it
    // builds and works with the provider's checks, which stand in a helper
    // the provider's default constructor calls (DESIGN 805)
    class DefaultRing
    : public cm::bounded_queue<DefaultRing> {
    public:
        using families = sgcl::families<cf::bounded_queue<int>>;
        using value_type = int;
        using size_type = size_t;

        DefaultRing() = default;

        bool try_emplace(const int& v) noexcept { if (_n == 2) { return false; } _cells[_n++] = v; return true; }
        size_type capacity() const noexcept { return 2; }
        size_type size() const noexcept { return _n; }
        void push(const int& v) noexcept { (void)try_emplace(v); }
        int pop() noexcept { return _cells[--_n]; }
        sgcl::optional<int> try_pop() noexcept { if (_n == 0) { return sgcl::nullopt; } return pop(); }

    private:
        int _cells[2] = {};
        size_type _n = 0;
    };
    static_assert(declares<DefaultRing, cf::bounded_queue<int>>);
    static_assert(noexcept(std::declval<DefaultRing&>().try_push(1)) && noexcept(std::declval<const DefaultRing&>().full()));

    // A ring and a map of the program's whose default constructor is
    // `D() noexcept = default;` (DESIGN 805): the checks the provider's
    // constructor calls compile there, with clang 23.1.2 and Apple clang 21,
    // and the class stays nothrow default constructible
    class QuietRing
    : public cm::bounded_queue<QuietRing> {
    public:
        using families = sgcl::families<cf::bounded_queue<int>>;
        using value_type = int;
        using size_type = size_t;

        QuietRing() noexcept = default;

        bool try_emplace(const int& v) noexcept { if (_n == 1) { return false; } _cell = v; ++_n; return true; }
        size_type capacity() const noexcept { return 1; }
        size_type size() const noexcept { return _n; }
        void push(const int& v) noexcept { (void)try_emplace(v); }
        int pop() noexcept { --_n; return _cell; }
        sgcl::optional<int> try_pop() noexcept { if (_n == 0) { return sgcl::nullopt; } return pop(); }

    private:
        int _cell = 0;
        size_type _n = 0;
    };
    static_assert(declares<QuietRing, cf::bounded_queue<int>> && std::is_nothrow_default_constructible_v<QuietRing>);

    class QuietMap
    : public cm::lookup<QuietMap> {
    public:
        using key_type = int;
        using mapped_type = int;
        using value_type = std::pair<const int, int>;

        QuietMap() noexcept = default;

        const value_type* find(const int& k) const noexcept { return k == _one.first ? &_one : end(); }
        const value_type* end() const noexcept { return &_one + 1; }

    private:
        value_type _one{1, 10};
    };
    static_assert(std::is_nothrow_default_constructible_v<QuietMap>);

    // A ring and a map of the program's, not templates, that define a
    // constructor in their body before a member whose return type is
    // deduced (auto size(), auto find()), the member the provider's check
    // names (DESIGN 805). The provider's constexpr constructor is
    // instantiated in that constructor's body, where the type is not yet
    // deduced; the check stands in a helper it calls outside constant
    // evaluation, instantiated at the end of the file, so the classes
    // compile as they did with the check in the methods (with the check in
    // the constructor itself, clang 23.1.2 and Apple clang 21: "static
    // assertion failed due to requirement 'requires (const (anonymous
    // namespace)::AutoRing &d) { <<error-expression>>; d.capacity(); }'",
    // and for AutoMap "'requires (const (anonymous namespace)::AutoMap &d,
    // const int &k) { <<error-expression>>; }'")
    class AutoRing
    : public cm::bounded_queue<AutoRing> {
    public:
        using families = sgcl::families<cf::bounded_queue<int>>;
        using value_type = int;
        using size_type = size_t;

        constexpr AutoRing() noexcept {}
        constexpr AutoRing(AutoRing&& other) noexcept : _cell(other._cell), _n(other._n) {}

        bool try_emplace(const int& v) noexcept { if (_n == 1) { return false; } _cell = v; ++_n; return true; }
        constexpr auto size() const noexcept { return _n; }
        constexpr size_type capacity() const noexcept { return 1; }
        void push(const int& v) noexcept { (void)try_emplace(v); }
        int pop() noexcept { --_n; return _cell; }
        sgcl::optional<int> try_pop() noexcept { if (_n == 0) { return sgcl::nullopt; } return pop(); }

    private:
        int _cell = 0;
        size_type _n = 0;
    };
    static_assert(declares<AutoRing, cf::bounded_queue<int>> && std::is_nothrow_default_constructible_v<AutoRing>);
    // made in constant evaluation too, where the helper is not called
    static_assert([] { AutoRing r; return r.size() == 0 && r.capacity() == 1; }());

    class AutoMap
    : public cm::lookup<AutoMap> {
    public:
        using key_type = int;
        using mapped_type = int;
        using value_type = std::pair<const int, int>;

        AutoMap() noexcept {}
        explicit AutoMap(int value) noexcept : _one{1, value} {}

        auto find(const int& k) const noexcept { return k == _one.first ? &_one : end(); }
        const value_type* end() const noexcept { return &_one + 1; }

    private:
        value_type _one{1, 10};
    };

    // A ring whose own full() hides the provider's, in the function over the
    // family too (it says full after one element)
    class OwnFullRing
    : public cm::bounded_queue<OwnFullRing> {
    public:
        using families = sgcl::families<cf::bounded_queue<int>>;
        using value_type = int;
        using size_type = size_t;

        bool try_emplace(const int&) noexcept { ++_n; return true; }
        size_type capacity() const noexcept { return 8; }
        size_type size() const noexcept { return _n; }
        bool full() const noexcept { return _n >= 1; }
        void push(const int& v) noexcept { (void)try_emplace(v); }
        int pop() noexcept { --_n; return 0; }
        sgcl::optional<int> try_pop() noexcept { if (_n == 0) { return sgcl::nullopt; } return pop(); }

    private:
        size_type _n = 0;
    };

    // A form with E other than the class does not exist, for a derived
    // class either
    template<class Q, class E>
    concept TryPushAs = requires(Q& q) { q.template try_push<E>(1); };
    static_assert(TryPushAs<bounded_queue<int>, bounded_queue<int>>);
    static_assert(!TryPushAs<bounded_queue<int>, spsc_queue<int>>);
    static_assert(TryPushAs<DerivedRing, MinRing>);
    static_assert(!TryPushAs<DerivedRing, DerivedRing>);

    // What the class gives, the forms find at the call: a class with
    // try_emplace, size and capacity has try_push, empty and full. A class
    // without them is refused by the provider's check, a static_assert in
    // a helper its default constructor calls, at the class's first object
    // (and by
    // empty()'s noexcept, which names size()): a hard error in a body
    // that no requires-expression or concept can observe (an object's
    // construction asks only for the declaration of the constructor), so
    // only this direction is a concept here
    template<class R>
    concept RingForms = requires(R& r, const R& c) {
        { r.try_push(1) } -> std::same_as<bool>;
        { c.empty() } -> std::same_as<bool>;
        { c.full() } -> std::same_as<bool>;
    };
    static_assert(RingForms<DefaultRing> && RingForms<MinRing> && RingForms<OwnFullRing> && RingForms<QuietRing> && RingForms<AutoRing>);
    static_assert(!RingForms<MinQueue>);   // no provider: no try_push or full

    // The hash and the equality of a map taking a std::string_view for a
    // std::string key
    struct StringHash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>()(s); }
    };

    // ---------------------------------------------------------------- functions over any member: the families as parameters
    // queue: push, size, empty, pop, try_pop; the sum of what came out
    int push_pop(declares<cf::queue<int>> auto& q) {
        q.push(1);
        q.push(2);
        q.push(3);
        int sum = q.size() == 3 && !q.empty() ? 0 : -100;
        sum += q.pop();
        while (auto v = q.try_pop()) {
            sum += *v;
        }
        return q.empty() && q.size() == 0 ? sum : -1;
    }

    size_t drain(declares<cf::queue<>> auto& q) {
        size_t n = 0;
        while (q.try_pop()) {
            ++n;
        }
        return n;
    }

    // bounded_queue: try_emplace and try_push until the ring is full; the
    // number in, which is its capacity
    size_t fill(declares<cf::bounded_queue<int>> auto& q) {
        size_t n = 0;
        int v = 0;
        while (!q.full()) {
            bool in = n % 2 == 0 ? q.try_emplace(v) : q.try_push(v);
            if (!in) {
                return 0;
            }
            ++n;
            ++v;
        }
        return q.try_push(v) || q.size() != q.capacity() ? 0 : n;
    }

    // associative: insert, emplace, find, contains, count, the walk, erase
    // by the key and under an iterator, size, empty, clear; true when every
    // answer was the family's
    template<class M>
    bool touch(declares<cf::associative<>> auto& m, const typename M::key_type& k1, const typename M::value_type& v1,
               const typename M::key_type& k2, const typename M::value_type& v2) {
        bool ok = m.empty() && m.size() == 0 && m.begin() == m.end();
        ok = ok && m.insert(v1).second && !m.insert(v1).second;
        ok = ok && m.emplace(v2).second && !m.emplace(v2).second;
        ok = ok && m.size() == 2 && !m.empty();
        ok = ok && m.contains(k1) && m.count(k2) == 1 && m.find(k1) != m.end();
        size_t walked = 0;
        for (auto it = m.begin(); it != m.end(); ++it) {
            ++walked;
        }
        ok = ok && walked == 2;
        ok = ok && m.erase(k1) == 1 && m.erase(k1) == 0 && !m.contains(k1) && m.find(k1) == m.end();
        auto after = m.erase(m.begin());   // the last one, under an iterator
        ok = ok && after == m.end() && m.empty() && m.count(k2) == 0;
        m.insert(v1);
        m.clear();
        return ok && m.empty() && m.size() == 0;
    }

    // lookup: try_emplace and value_or
    template<class M>
    long read(declares<cf::lookup<>> auto& m, const typename M::key_type& k, const typename M::mapped_type& x, const typename M::key_type& absent) {
        if (!m.try_emplace(k, x).second || m.try_emplace(k, x).second) {
            return -1;
        }
        return long(m.value_or(k, typename M::mapped_type())) * 10 + long(m.value_or(absent, typename M::mapped_type()));
    }

    int count_or(const declares<cf::lookup<>> auto& m, int key) {
        return m.value_or(key, -1);
    }

    // sketch: add of a number, a text and bytes, clone, to_bytes, from_bytes,
    // merge, clear; true when every answer was the family's
    template<class S> requires declares<S, cf::sketch>
    bool sketch_round(S& s) {
        auto empty = s.to_bytes();
        s.add(uint64_t(7));
        s.add(std::string_view("text"));
        const sgcl::byte raw[] = {sgcl::byte('b'), sgcl::byte('y'), sgcl::byte('t'), sgcl::byte('e'), sgcl::byte('s')};
        s.add(sgcl::span<const sgcl::byte>(raw));   // the contract's form: bytes read through a span
        auto full = s.to_bytes();
        bool ok = !(full == empty);
        S copy = s.clone();
        ok = ok && copy.to_bytes() == full;
        auto back = S::from_bytes(full);
        ok = ok && back && back->to_bytes() == full;
        auto blank = S::from_bytes(empty);
        ok = ok && blank;
        if (!ok) {
            return false;
        }
        blank->merge(s);                    // the union with an empty sketch is the sketch
        ok = blank->to_bytes() == full;
        s.clear();
        return ok && s.to_bytes() == empty && copy.to_bytes() == full;
    }

    template<class S> requires declares<S, cf::sketch>
    bool round_trips(const S& s) {
        auto bytes = s.to_bytes();
        auto back = S::from_bytes(bytes);
        return back && back->to_bytes() == bytes;
    }

    // ---------------------------------------------------------------- the sketches in the atomic protocol
    static_assert(sgcl::req::handle<bloom_filter>);
    static_assert(sgcl::req::handle<count_min_sketch>);
    static_assert(sgcl::req::handle<hyperloglog>);
    static_assert(!sgcl::req::handle<cqueue<int>> && !sgcl::req::handle<cmap<int, int>>);   // structures of one place, not handles
    // a bloom_filter needs its expected count, so its atomic has no default;
    // the other two default to their default sketch
    static_assert(!std::is_default_constructible_v<sgcl::atomic<bloom_filter>>);
    static_assert(std::is_default_constructible_v<sgcl::atomic<count_min_sketch>>);
    static_assert(std::is_default_constructible_v<sgcl::atomic<hyperloglog>>);
    static_assert(sizeof(sgcl::atomic<hyperloglog>) == sizeof(void*));

    // An atomic of a sketch loads, stores, exchanges and compares by
    // identity; what it loads is the sketch itself, a copy that shares the
    // state; an atomic_ref writes the handle in place
    template<class S, class Add, class Seen>
    void the_word(S a, S b, Add add, Seen seen) {
        sgcl::atomic<S> slot(a);
        EXPECT_TRUE(slot.load() == a);
        slot.store(b);
        EXPECT_TRUE(slot.load() == b);
        S expected = a;                         // another sketch: no exchange, expected loaded
        EXPECT_FALSE(slot.compare_exchange_strong(expected, a));
        EXPECT_TRUE(expected == b);
        EXPECT_TRUE(slot.compare_exchange_strong(expected, a));
        EXPECT_TRUE(slot.load() == a);
        EXPECT_TRUE(slot.exchange(b) == a);
        S loaded = slot.load();
        add(loaded);                            // through the loaded copy: b's state
        EXPECT_TRUE(seen(b));
        EXPECT_FALSE(seen(a));
        S spot = a;
        sgcl::atomic_ref<S> ref(spot);
        EXPECT_TRUE(ref.load() == a);
        ref.store(b);
        EXPECT_TRUE(spot == b);
        EXPECT_TRUE(ref.exchange(a) == b);
        EXPECT_TRUE(spot == a);
    }
}

// ---------------------------------------------------------------- every operation through the family's form
TEST(ConcurrentFamilies_Tests, EveryQueueThroughTheFamily) {
    cqueue<int> q;
    cstack<int> st;
    cpriority<int> p;
    bounded_queue<int> b(8);
    spsc_queue<int> s(8);
    MinQueue mq;
    MinRing mr(8);
    DerivedQueue dq;
    EXPECT_EQ(push_pop(q), 6);
    EXPECT_EQ(push_pop(st), 6);
    EXPECT_EQ(push_pop(p), 6);
    EXPECT_EQ(push_pop(b), 6);
    EXPECT_EQ(push_pop(s), 6);
    EXPECT_EQ(push_pop(mq), 6);
    EXPECT_EQ(push_pop(mr), 6);
    EXPECT_EQ(push_pop(dq), 6);
}

TEST(ConcurrentFamilies_Tests, EveryRingThroughTheFamily) {
    bounded_queue<int> b(4);
    spsc_queue<int> s(4);
    MinRing mr(4);
    DerivedRing dr;
    EXPECT_EQ(fill(b), 4u);
    EXPECT_EQ(fill(s), 4u);
    EXPECT_EQ(fill(mr), 4u);
    EXPECT_EQ(fill(dr), 2u);
    EXPECT_EQ(drain(b), 4u);
    EXPECT_EQ(drain(s), 4u);
    EXPECT_EQ(drain(mr), 4u);
    EXPECT_EQ(drain(dr), 2u);
    EXPECT_TRUE(b.empty() && s.empty() && mr.empty() && dr.empty());
}

TEST(ConcurrentFamilies_Tests, EveryMapAndSetThroughTheFamily) {
    cmap<int, int> m;
    csorted_map<int, int> sm;
    cset<int> s;
    csorted_set<int> ss;
    MinMap mm;
    EXPECT_TRUE((touch<cmap<int, int>>(m, 1, {1, 10}, 2, {2, 20})));
    EXPECT_TRUE((touch<csorted_map<int, int>>(sm, 1, {1, 10}, 2, {2, 20})));
    EXPECT_TRUE((touch<cset<int>>(s, 1, 1, 2, 2)));
    EXPECT_TRUE((touch<csorted_set<int>>(ss, 1, 1, 2, 2)));
    EXPECT_TRUE((touch<MinMap>(mm, 1, {1, 10}, 2, {2, 20})));
    EXPECT_EQ((read<cmap<int, int>>(m, 3, 7, 4)), 70);
    EXPECT_EQ((read<csorted_map<int, int>>(sm, 3, 7, 4)), 70);
    EXPECT_EQ(read<MinMap>(mm, 3, 7, 4), 70);
    EXPECT_EQ(count_or(m, 3), 7);
    EXPECT_EQ(count_or(sm, 4), -1);
    EXPECT_EQ(count_or(mm, 3), 7);
}

TEST(ConcurrentFamilies_Tests, EverySketchThroughTheFamily) {
    bloom_filter f(100);
    count_min_sketch c;
    hyperloglog h;
    MinSketch ms;
    EXPECT_TRUE(round_trips(f));   // empty
    EXPECT_TRUE(round_trips(c));
    EXPECT_TRUE(round_trips(h));
    EXPECT_TRUE(round_trips(ms));
    EXPECT_TRUE(sketch_round(f));
    EXPECT_TRUE(sketch_round(c));
    EXPECT_TRUE(sketch_round(h));
    EXPECT_TRUE(sketch_round(ms));
    for (uint64_t i = 0; i < 50; ++i) {
        f.add(i);
        c.add(i);
        h.add(i);
        ms.add(i);
    }
    EXPECT_TRUE(round_trips(f));
    EXPECT_TRUE(round_trips(c));
    EXPECT_TRUE(round_trips(h));
    EXPECT_TRUE(round_trips(ms));
}

// ---------------------------------------------------------------- the atomic protocol
TEST(ConcurrentFamilies_Tests, ASketchOfTheAtomicProtocol) {
    the_word(bloom_filter(100), bloom_filter(100),
             [](bloom_filter& f) { f.add(uint64_t(5)); },
             [](const bloom_filter& f) { return f.contains(uint64_t(5)); });
    the_word(count_min_sketch(), count_min_sketch(),
             [](count_min_sketch& c) { c.add(std::string_view("k"), 3); },
             [](const count_min_sketch& c) { return c.estimate(std::string_view("k")) == 3; });
    the_word(hyperloglog(), hyperloglog(),
             [](hyperloglog& h) { h.add(uint64_t(9)); },
             [](const hyperloglog& h) { return h.estimate() > 0.5; });
    sgcl::atomic<hyperloglog> fresh;            // a default sketch of its own
    EXPECT_EQ(fresh.load().estimate(), 0.0);
}

// ---------------------------------------------------------------- what the providers carry
TEST(ConcurrentFamilies_Tests, TheProvidersOverAClassOfTheProgram) {
    // a class with `= default` constructor: the provider's forms over its own
    DefaultRing d;
    EXPECT_TRUE(d.empty() && !d.full());
    EXPECT_TRUE(d.try_push(1));
    int two = 2;
    EXPECT_TRUE(d.try_push(two));
    EXPECT_TRUE(d.full() && !d.empty());
    EXPECT_FALSE(d.try_push(3));
    EXPECT_EQ(drain(d), 2u);

    // the class's own full() wins over the provider's, called directly and
    // through the family
    OwnFullRing o;
    EXPECT_TRUE(o.try_push(1));                // the provider's, over its try_emplace
    EXPECT_EQ(o.size(), 1u);
    EXPECT_TRUE(o.full());                     // its own: the provider's would say 1 of 8
    EXPECT_FALSE(o.empty());                   // the provider's
    auto full = [](const declares<cf::bounded_queue<>> auto& q) { return q.full(); };
    EXPECT_TRUE(full(o));

    // a ring and a map with `D() noexcept = default;`: made, and the
    // provider's forms over them
    QuietRing r;
    EXPECT_TRUE(r.empty() && !r.full());
    EXPECT_TRUE(r.try_push(4));
    EXPECT_TRUE(r.full());
    EXPECT_FALSE(r.try_push(5));
    EXPECT_EQ(r.pop(), 4);
    QuietMap one;
    EXPECT_EQ(one.value_or(1, -1), 10);
    EXPECT_EQ(one.value_or(2, -1), -1);

    // a ring and a map that define a constructor before an auto member:
    // made, moved, and the provider's forms over them
    AutoRing a;
    EXPECT_TRUE(a.empty() && !a.full());
    EXPECT_TRUE(a.try_push(7));
    EXPECT_TRUE(a.full());
    EXPECT_FALSE(a.try_push(8));
    AutoRing moved(std::move(a));
    EXPECT_TRUE(moved.full());
    EXPECT_EQ(moved.pop(), 7);
    EXPECT_TRUE(moved.empty());
    AutoMap auto_map(20);
    EXPECT_EQ(auto_map.value_or(1, -1), 20);
    EXPECT_EQ(auto_map.value_or(2, -1), -1);
    EXPECT_EQ(AutoMap().value_or(1, -1), 10);

    // value_or of the program's map, by the key and with the fallback
    MinMap m;
    EXPECT_EQ(m.value_or(1, -1), -1);
    m.try_emplace(1, 10);
    EXPECT_EQ(m.value_or(1, -1), 10);
    EXPECT_EQ(m.value_or(INT_MIN, -1), -1);
}

TEST(ConcurrentFamilies_Tests, ARingsTryPushIsItsTryEmplace) {
    bounded_queue<std::string> q(2);
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.full());
    std::string a = "a", b = "b", c = "c";
    EXPECT_TRUE(q.try_push(a));               // a copy
    EXPECT_EQ(a, "a");
    EXPECT_FALSE(q.empty());
    EXPECT_FALSE(q.full());
    EXPECT_TRUE(q.try_push(std::move(b)));    // moved in
    EXPECT_TRUE(q.full());
    EXPECT_FALSE(q.try_push(std::move(c)));   // full: the value left as it was
    EXPECT_EQ(c, "c");
    EXPECT_FALSE(q.try_push(a));
    EXPECT_EQ(q.size(), 2u);
    EXPECT_EQ(*q.try_pop(), "a");
    EXPECT_FALSE(q.full());
    EXPECT_EQ(q.pop(), "b");
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.try_pop());
}

TEST(ConcurrentFamilies_Tests, TheSmallestRings) {
    // a bounded_queue of at least two cells, an spsc_queue of one
    bounded_queue<int> q(0);
    EXPECT_EQ(q.capacity(), 2u);
    EXPECT_TRUE(q.empty() && !q.full());
    EXPECT_TRUE(q.try_push(1) && q.try_push(2));
    EXPECT_TRUE(q.full() && !q.empty());
    EXPECT_FALSE(q.try_push(3));

    spsc_queue<int> s(0);
    EXPECT_EQ(s.capacity(), 1u);
    EXPECT_TRUE(s.empty() && !s.full());
    int one = 1;
    EXPECT_TRUE(s.try_push(one));
    EXPECT_TRUE(s.full() && !s.empty());
    EXPECT_FALSE(s.try_push(2));
    EXPECT_EQ(s.pop(), 1);
    EXPECT_TRUE(s.empty() && !s.full());
    s.push(5);                                // push over the provider's try_push
    EXPECT_EQ(*s.try_pop(), 5);

    bounded_queue<int> r(3);                  // rounded up to a power of two
    EXPECT_EQ(r.capacity(), 4u);
    for (int i = 0; i < 4; ++i) {
        EXPECT_FALSE(r.full());
        EXPECT_TRUE(r.try_push(i));
    }
    EXPECT_TRUE(r.full());

    MinRing m(0);                             // a ring of the program's of no cell
    EXPECT_TRUE(m.empty() && m.full());
    EXPECT_FALSE(m.try_push(1));
}

TEST(ConcurrentFamilies_Tests, ARingsTryPushOfAThrowingCopy) {
    // the copy throws out of try_push, the ring as it was (try_push.md): in
    // a bounded_queue the position was won first, so its cell is published
    // without an element and counts in size until a pop passes over it;
    // an spsc_queue moves its tail only once the element is in. A move
    // after it goes in
    bounded_queue<CopyThrows> q(2);
    spsc_queue<CopyThrows> s(2);
    CopyThrows v(7);
    CopyThrows::armed = true;
    EXPECT_THROW(q.try_push(v), std::runtime_error);
    EXPECT_THROW(s.try_push(v), std::runtime_error);
    CopyThrows::armed = false;
    EXPECT_EQ(q.size(), 1u);
    EXPECT_FALSE(q.empty());
    EXPECT_FALSE(q.try_pop());   // the empty cell passed over
    EXPECT_TRUE(q.empty());
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(q.try_push(std::move(v)));
    EXPECT_TRUE(s.try_push(CopyThrows(8)));
    EXPECT_EQ(q.pop().value, 7);
    EXPECT_EQ(s.pop().value, 8);
    EXPECT_TRUE(q.empty() && s.empty());
}

TEST(ConcurrentFamilies_Tests, ARingsTryPushOfABracedElement) {
    bounded_queue<std::pair<int, std::string>> q(4);
    EXPECT_TRUE(q.try_push({1, "one"}));
    spsc_queue<std::pair<int, int>> s(4);
    EXPECT_TRUE(s.try_push({2, 3}));
    EXPECT_EQ(q.pop().second, "one");
    EXPECT_EQ(s.pop().second, 3);
}

TEST(ConcurrentFamilies_Tests, AnyQueueThroughTheFamily) {
    cqueue<int> q;
    cstack<int> st;
    cpriority<int> p;
    bounded_queue<int> b(8);
    spsc_queue<int> s(8);
    EXPECT_EQ(drain(q), 0u);
    EXPECT_EQ(drain(b), 0u);
    for (int i = 0; i < 3; ++i) {
        q.push(i);
        st.push(i);
        p.push(i);
        b.push(i);
        s.push(i);
    }
    EXPECT_EQ(drain(q), 3u);
    EXPECT_EQ(drain(st), 3u);
    EXPECT_EQ(drain(p), 3u);
    EXPECT_EQ(drain(b), 3u);
    EXPECT_EQ(drain(s), 3u);
    EXPECT_TRUE(q.empty() && st.empty() && p.empty() && b.empty() && s.empty());
}

TEST(ConcurrentFamilies_Tests, ValueOrByTheKeyType) {
    cmap<int, int> m;
    csorted_map<int, int> sm;
    EXPECT_EQ(m.value_or(1, -1), -1);         // empty
    EXPECT_EQ(sm.value_or(1, -1), -1);
    m.try_emplace(1, 10);
    sm.try_emplace(1, 10);
    EXPECT_EQ(m.value_or(1, -1), 10);
    EXPECT_EQ(sm.value_or(1, -1), 10);
    EXPECT_EQ(m.value_or(2, -1), -1);
    EXPECT_EQ(sm.value_or(0, -1), -1);
    EXPECT_EQ(count_or(m, 1), 10);
    EXPECT_EQ(count_or(sm, 1), 10);
    // the fallback an element of the map: the copy of it comes back
    auto it = m.find(1);
    EXPECT_EQ(m.value_or(5, it->second), 10);
    EXPECT_EQ(m.erase(1), 1u);
    EXPECT_EQ(sm.erase(1), 1u);
    EXPECT_EQ(m.value_or(1, -1), -1);         // erased
    EXPECT_EQ(sm.value_or(1, -1), -1);
    EXPECT_EQ(count_or(m, 1), -1);
    // the limits of the key type
    m.try_emplace(INT_MIN, 1);
    sm.try_emplace(INT_MAX, 2);
    EXPECT_EQ(m.value_or(INT_MIN, 0), 1);
    EXPECT_EQ(sm.value_or(INT_MAX, 0), 2);
    EXPECT_EQ(sm.value_or(INT_MIN, 0), 0);
}

TEST(ConcurrentFamilies_Tests, ValueOrByAKeyOfAnotherType) {
    // a map whose lookups are not transparent: the key converts to the key
    // type at the call; one whose hash and equality are, and a sorted map
    // whose order is: the key is looked up as it is
    cmap<std::string, int> plain;
    sgcl::concurrent::map<std::string, int, StringHash, std::equal_to<>> hashed;
    sgcl::concurrent::sorted_map<std::string, int, std::less<>> ordered;
    plain.try_emplace("alice", 1);
    hashed.try_emplace("alice", 2);
    ordered.try_emplace("alice", 3);
    std::string_view view = "alice";
    EXPECT_EQ(plain.value_or("alice", 0), 1);
    EXPECT_EQ(plain.value_or(std::string(view), 0), 1);
    EXPECT_EQ(hashed.value_or(view, 0), 2);
    EXPECT_EQ(hashed.value_or("alice", 0), 2);
    EXPECT_EQ(hashed.value_or(std::string_view("bob"), 0), 0);
    EXPECT_EQ(ordered.value_or(view, 0), 3);
    EXPECT_EQ(ordered.value_or("bob", 0), 0);
    EXPECT_EQ(ordered.value_or(std::string(), 0), 0);   // the empty key
    EXPECT_EQ(hashed.value_or(std::string_view(), 0), 0);
    // a map of the program's without a transparent hash or order: the key
    // of another type converts, through the form by the key type
    MinMap mm;
    mm.try_emplace(1, 5);
    EXPECT_EQ(mm.value_or(short(1), 0), 5);
    EXPECT_EQ(mm.value_or(1L, 0), 5);
}

TEST(ConcurrentFamilies_Tests, ValueOrOfABracedKeyAndFallback) {
    csorted_map<std::pair<int, int>, std::string> m;
    m.try_emplace(std::pair(1, 2), "a");
    EXPECT_EQ(m.value_or({1, 2}, {}), "a");
    EXPECT_EQ(m.value_or({2, 1}, {}), "");
    EXPECT_EQ(m.value_or({2, 1}, {"none"}), "none");
}

TEST(ConcurrentFamilies_Tests, AConcurrentWeakContainersContainsIsItsCount) {
    sgcl::tracked_ptr<Node> a = sgcl::make_tracked<Node>(1);
    sgcl::tracked_ptr<Node> b = sgcl::make_tracked<Node>(2);
    sgcl::tracked_ptr<Node> null;
    sgcl::concurrent::weak_map<Node, int> m;
    sgcl::concurrent::weak_set<Node> s;
    EXPECT_FALSE(m.contains(a));
    EXPECT_FALSE(s.contains(null));
    m.insert(a, 1);
    s.insert(b);
    EXPECT_TRUE(m.contains(a));
    EXPECT_FALSE(m.contains(b));
    EXPECT_FALSE(m.contains(null));
    EXPECT_TRUE(s.contains(b));
    EXPECT_FALSE(s.contains(a));
    EXPECT_EQ(m.erase(a), 1u);
    EXPECT_FALSE(m.contains(a));
    s.clear();
    EXPECT_FALSE(s.contains(b));
    static_assert(noexcept(m.contains(a)));
}
