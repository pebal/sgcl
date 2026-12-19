// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the codes of
// the escape probe (DESIGN 1039, 1042), information all — H3 (an empty handle's state dereferenced before a test),
// K3 (a secret kept past close()), K4 (a secret handed out by a conversion), L1 (the literal constructors), E5 (a
// broken precondition's throw reached from a noexcept operator or getter), M2 (what M1 leaves out), P2 (raw
// addresses not zeroed, void* fields) and S4 (pieces of a text returned as strings). The bodies the codes read lie
// in src/escape.cxx, the one unit that includes this header, which holds K2's functions too. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/crypto/secret.h>

#include <concepts>
#include <cstddef>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <vector>

namespace sgcl::fixture {
    // ---- H3 -------------------------------------------------------------------------------------------------------
    struct EscapeState;

    // a handle its default constructor leaves empty
    class empty_handle {   // expect: H4
    public:
        empty_handle() noexcept = default;
        explicit operator bool() const noexcept {
            return (bool)_s;
        }
        int size() const;               // its body dereferences first (src/escape.cxx)
        int tested() const;             // tests the word first
        int held_first() const;         // calls a helper that tests it
        int bool_first() const;         // tests through operator bool
        int through_private() const;    // reaches the private _get untested
        int through_tested() const;     // reaches the private _get after a test
        async::task<int> async_count() const {   // expect: H3: hands the word to a coroutine untested
            return _co_count(_s);
        }
        async::task<int> async_checked() const {
            if (!_s) {
                return _co_fail();
            }
            return _co_count(_s);
        }
        friend bool operator==(const empty_handle& a, const empty_handle& b) noexcept {
            return a._s == b._s;
        }

    private:
        static async::task<int> _co_count(tracked_ptr<EscapeState> s);
        static async::task<int> _co_fail();
        int _get() const;
        tracked_ptr<EscapeState> _s;
    };

    // a handle whose default constructor makes its state: no method is listed
    class made_handle {   // expect: H4
    public:
        made_handle();
        int size() const;

    private:
        tracked_ptr<EscapeState> _s;
    };

    // a default constructor delegating to one that makes the state (src/escape.cxx): nothing is empty, none
    class deleg_handle {   // expect: H4
    public:
        deleg_handle()
        : deleg_handle(1) {
        }
        explicit deleg_handle(int n);
        int size() const;   // dereferences first

    private:
        tracked_ptr<EscapeState> _s;
    };

    // a default constructor delegating to the copy constructor from a made value (`xpath() :
    // xpath(parse("/").value())`): the state is the value's, none
    class copied_handle {   // expect: H4
    public:
        copied_handle()
        : copied_handle(prototype()) {
        }
        copied_handle(const copied_handle&) = default;
        static const copied_handle& prototype();
        int size() const;   // dereferences first

    private:
        explicit copied_handle(int n);
        tracked_ptr<EscapeState> _s;
    };

    // a default constructor delegating to one whose body lies in no unit: undecided
    class remote_handle {   // expect: H4
    public:
        remote_handle()
        : remote_handle(1) {
        }
        explicit remote_handle(int n);
        int size() const;   // dereferences first

    private:
        tracked_ptr<EscapeState> _s;
    };

    // a sync wrapper declared before its async entry, the coroutine reaching the state through two free coroutines
    // (src/escape.cxx): both entries are listed, whatever the order of the methods
    class depth_handle {   // expect: H4
    public:
        depth_handle() noexcept = default;
        int size_sync() const {   // expect: H3: through async_size
            return async_size().wait();
        }
        async::task<int> async_size() const noexcept {   // expect: H3: hands the word to _co_size
            return _co_size(_s);
        }

    private:
        static async::task<int> _co_size(tracked_ptr<EscapeState> s);
        tracked_ptr<EscapeState> _s;
    };

    // the same with the async entry declared first
    class depth2_handle {   // expect: H4
    public:
        depth2_handle() noexcept = default;
        async::task<int> async_size() const noexcept {   // expect: H3: hands the word to _co_size
            return _co_size(_s);
        }
        int size_sync() const {   // expect: H3: through async_size
            return async_size().wait();
        }

    private:
        static async::task<int> _co_size(tracked_ptr<EscapeState> s);
        tracked_ptr<EscapeState> _s;
    };

    // a coroutine handing the word on to another coroutine of the class, which dereferences it
    class chain_handle {   // expect: H4
    public:
        chain_handle() noexcept = default;
        async::task<int> async_size() const noexcept {   // expect: H3: a hand-off chained
            return _co_outer(_s);
        }

    private:
        static async::task<int> _co_outer(tracked_ptr<EscapeState> s);
        static async::task<int> _co_inner(tracked_ptr<EscapeState> s);
        tracked_ptr<EscapeState> _s;
    };

    // a free helper handed the word dereferences it (listed at the helper); an inline wrapper reaching a public
    // out-of-line method (listed there, as that method's own row); a lambda's body (not seen)
    class misc_handle {   // expect: H4
    public:
        misc_handle() noexcept = default;
        int by_helper() const;
        int by_lambda() const;
        int wrapped() const {
            return counted();
        }
        int counted() const;   // dereferences first

    private:
        tracked_ptr<EscapeState> _s;
    };

    // ---- K3 -------------------------------------------------------------------------------------------------------
    struct KeepsState;
    struct HandsState;
    struct OpenState;

    // a public class whose close() resets one secret of its state and not the other
    class keeps_key {   // expect: H4
    public:
        keeps_key();
        void close();

    private:
        tracked_ptr<KeepsState> _s;
    };

    // its close hands the state to a function whose body lies in no unit: undecided
    class hands_key {   // expect: H4
    public:
        hands_key();
        void close();

    private:
        tracked_ptr<HandsState> _s;
    };

    // its close drops the state whole: the secret waits for a later collector-run destructor, listed
    struct DropState;
    class drop_key {   // expect: H4
    public:
        drop_key();
        void close();

    private:
        tracked_ptr<DropState> _s;
    };

    // close() through a template helper handing a lambda to a gate whose close calls it (crypto's close_keys and
    // KeyGate::close): the lambda moves the secret out, none (src/escape.cxx); the same through a gate's close whose
    // body lies in no unit: whether it calls the lambda is not seen, undecided
    struct K3Gate {
        unsigned end = 0;
        template<class W>
        static void call_wipe(W& wipe) noexcept {
            wipe();
        }
        template<class W>
        void close(W&& wipe) noexcept {
            if (end++ == 0) {
                call_wipe(wipe);
            }
        }
        template<class W>
        void close_later(W&& wipe) noexcept;
    };
    template<class S>
    void k3_close_keys(S& s) noexcept {
        s.gate.close([&s]() noexcept { s.wipe(); });
    }
    template<class S>
    void k3_close_later(S& s) noexcept {
        s.gate.close_later([&s]() noexcept { s.wipe(); });
    }
    struct K3GateState;
    class k3_gate_key {   // expect: H4
    public:
        k3_gate_key();
        void close() noexcept;

    private:
        tracked_ptr<K3GateState> _s;
    };
    // close() swapping its list of secrets with an empty one (openpgp's `std::vector<T>().swap(subkeys)`): none
    struct K3SwapState;
    class k3_swap_key {   // expect: H4
    public:
        k3_swap_key();
        void close() noexcept;

    private:
        tracked_ptr<K3SwapState> _s;
    };
    struct K3LaterState;
    class k3_later_key {   // expect: H4
    public:
        k3_later_key();
        void close() noexcept;

    private:
        tracked_ptr<K3LaterState> _s;
    };

    // no close(): listed apart
    class open_key {   // expect: H4
    public:
        open_key();

    private:
        tracked_ptr<OpenState> _s;
    };

    // a value holding a secret itself, without close(): no work of its own, none
    struct login {
        string user;
        crypto::secret_text password;
    };

    // ---- K4 -------------------------------------------------------------------------------------------------------
    struct KeyHolderState;

    class key_holder {   // expect: H4
    public:
        key_holder();
        string to_pem() const;                    // expect: K4: the secret as a string
        crypto::secret_bytes to_string() const;   // expect: K4: text as secret_bytes
        crypto::secret_text to_text() const;      // its form
        string to_display() const;                // reads no secret

    private:
        tracked_ptr<KeyHolderState> _s;
    };

    // ---- L1 -------------------------------------------------------------------------------------------------------
    struct literal_error {
        int code = 0;
        string message() const {
            return string("bad literal");
        }
    };

    // the whole form: none
    class literal_ok {
    public:
        static expected<literal_ok, literal_error> parse(string_view text);
        explicit literal_ok(string_view text) {
            auto r = parse(text);
            if (!r) {
                throw bad_expected_access<literal_error>(r.error());
            }
            _n = r->_n;
        }
        template<std::same_as<std::nullptr_t> P>
        literal_ok(P) = delete;

    private:
        literal_ok() noexcept = default;
        int _n = 0;
    };

    class no_literal {   // expect: L1: parse without the explicit constructor
    public:
        static expected<no_literal, literal_error> parse(string_view text);

    private:
        int _n = 0;
    };

    class implicit_literal {
    public:
        static expected<implicit_literal, literal_error> parse(string_view text);
        implicit_literal(string_view text);   // expect: L1: not explicit
        implicit_literal(std::nullptr_t) = delete;
    };

    class throws_wrong {
    public:
        static expected<throws_wrong, literal_error> parse(string_view text);
        explicit throws_wrong(string_view text) {   // expect: L1: throws invalid_argument
            if (!parse(text)) {
                throw std::invalid_argument("throws_wrong");
            }
        }
        throws_wrong(std::nullptr_t) = delete;
    };

    class no_null_delete {
    public:
        static expected<no_null_delete, literal_error> parse(string_view text);
        explicit no_null_delete(string_view text) {   // expect: L1: no deleted nullptr_t constructor
            auto r = parse(text);
            if (!r) {
                throw bad_expected_access<literal_error>(r.error());
            }
        }
    };

    // a text constructor of a class without parse: no literal constructor, none (RULES asks the deleted nullptr_t
    // of literal constructors alone)
    class text_only {
    public:
        explicit text_only(string_view text);
    };

    // the bool-deleting template beside the literal constructor is no deletion of std::nullptr_t
    class bool_deleted {
    public:
        static expected<bool_deleted, literal_error> parse(string_view text);
        explicit bool_deleted(string_view text) {   // expect: L1: no deleted nullptr_t constructor
            auto r = parse(text);
            if (!r) {
                throw bad_expected_access<literal_error>(r.error());
            }
        }
        template<std::same_as<bool> B>
        bool_deleted(B) = delete;
    };

    // a document's value node: its constructor from text makes a string node (DESIGN 234's form): undecided
    class doc_node {
    public:
        static expected<doc_node, literal_error> parse(string_view text);
        doc_node(string_view text);   // expect: L1: not explicit, undecided
        doc_node(double v);
        doc_node(std::nullptr_t) = delete;
    };

    // a store (a handle on its state) with parse: whether its text form is a value's the tree cannot tell, undecided
    class store_parsed {   // expect: L1, H4: no literal constructor, undecided
    public:
        static expected<store_parsed, literal_error> parse(string_view text);

    private:
        tracked_ptr<EscapeState> _s;
    };

    // ---- E5 -------------------------------------------------------------------------------------------------------
    [[noreturn]] void e5_fail();   // its body lies in no unit

    class e5_value {
    public:
        int checked() const;   // throws std::logic_error (src/escape.cxx)
        int sized() const;     // throws std::length_error alone (src/escape.cxx)
        int value() const noexcept {
            return checked();   // expect: E5: a getter
        }
        friend bool operator==(const e5_value& a, const e5_value& b) noexcept {
            return a.checked() == b.checked();   // expect: E5: an operator
        }
        int plus(int x) const noexcept {
            return checked() + x;   // not a getter (E4 leaves a precondition's throw to the caller)
        }
        int count() const noexcept {
            if (_v == 0) {
                e5_fail();   // expect: E5, E7: a [[noreturn]] function of another unit; E7: no unit holds the body it reaches, undecided
            }
            return _v;
        }
        int size() const noexcept {
            return sized();   // a length_error is not followed
        }

    private:
        int _v = 0;
    };

    // package 1341 (review D3): a getter whose callee throws two broken preconditions names the least of them by
    // name (std::invalid_argument before std::out_of_range), not the first its walk met (src/escape.cxx)
    class e5_twice {
    public:
        int both() const;   // throws std::out_of_range, then std::invalid_argument (src/escape.cxx)
        int value() const noexcept {
            return both();   // expect: E5: a getter
        }

    private:
        int _v = 0;
    };

    // calls whose object the body tested before, and a lambda's call operator: none
    class e5_guarded {
    public:
        int by_if() const noexcept {
            if (!_p) {
                return 0;
            }
            return _p->checked();
        }
        bool by_or() const noexcept {
            return !_p || _p->checked() > 0;
        }
        bool by_and() const noexcept {
            return _p != nullptr && _p->checked() > 0;
        }
        int by_lambda() const noexcept {
            auto f = [this]() noexcept {
                return _v.checked();
            };
            return f();
        }
        int unguarded() const noexcept {
            return _p->checked();   // expect: E5: a getter, undecided (only the object's fields reach it)
        }
        friend int operator+(const e5_guarded& a, int b) noexcept {
            return a._v.checked() + b;   // expect: E5: an operator, decided (a parameter reaches it)
        }

    private:
        const e5_value* _p = nullptr;
        e5_value _v;
    };

    // ---- M2 -------------------------------------------------------------------------------------------------------
    struct M2Fixed {
        int a[8] = {};
    };

    // made managed by src/escape.cxx
    struct M2Record {
        std::unique_ptr<M2Fixed> fixed;     // expect: M2: a fixed-size unique_ptr
        std::unique_ptr<M2Fixed> marked;    // plain: 32 bytes a record, measured in Escape.Marked
        std::vector<int> cited;             // plain: 1.5 MB less peak RSS in rules_lint_test
        std::vector<int> tested;            // plain: bounded, its test tests/core/escape_test.cpp
        std::vector<int> bare;              // plain: a small table   // expect: M2: a mark without a measurement
        std::vector<int> design;            // plain: as agreed (DESIGN 886)   // expect: M2: a mark citing a DESIGN entry
    };

    // a class template made managed (src/escape.cxx): the nested struct's unique_ptr is read in the instantiation;
    // the one whose type names the template parameter is left out
    template<class T>
    struct M2Templ {
        struct Counters {
            long n[8] = {};
        };
        std::unique_ptr<Counters> counters;   // expect: M2: a fixed-size unique_ptr of the instantiation
        std::unique_ptr<T> param;
    };

    // a record made managed (src/escape.cxx) holding records by value: M1 reads the growing one through it, M2 the
    // fixed-size unique_ptrs inside the others (time's ZoneRegistry holding concurrent::map, whose SplitList holds
    // unique_ptr<Counters>)
    struct M2Grow {
        std::vector<int> v;
    };
    struct M2Inner {
        std::unique_ptr<M2Fixed> counters;   // expect: M2: held by value inside M2Outer
    };
    template<class T>
    struct M2InnerT {
        struct Counters {
            long n[16] = {};
        };
        std::unique_ptr<Counters> counters;   // expect: M2: held by value, the instantiation's
        T value{};
    };
    struct M2Outer {
        M2Grow grow;   // expect: M1: the vector inside
        M2Inner inner;
        M2InnerT<int> templ;
        int n = 0;
    };

    // ---- P2 -------------------------------------------------------------------------------------------------------
    struct P2Target {
        int v = 0;
    };

    // a slice's bounds beside its owner, one of them not zeroed
    class p2_bounds {   // expect: P2: _end not zeroed
    public:
        ~p2_bounds() {
            *(const char* volatile*)&_begin = nullptr;
        }

    private:
        string _owner;
        const char* _begin = nullptr;
        const char* _end = nullptr;
    };

    // both bounds zeroed: none
    class p2_zeroed {
    public:
        ~p2_zeroed() {
            *(const char* volatile*)&_begin = nullptr;
            *(const char* volatile*)&_end = nullptr;
        }

    private:
        string _owner;
        const char* _begin = nullptr;
        const char* _end = nullptr;
    };

    // an iterator without a zeroing destructor
    class p2_iterator {   // expect: P2: an iterator
    public:
        using iterator_category = std::forward_iterator_tag;
        int operator*() const noexcept {
            return *_p;
        }

    private:
        const int* _p = nullptr;
    };

    // a pointer to a record some unit makes managed (src/escape.cxx), beside a tracked word
    class p2_managed {   // expect: P2: the target is managed
        tracked_ptr<int> _owner;
        P2Target* _target = nullptr;   // expect: P1: a managed record (P1 beside P2)
    };

    // a pointer to a record no unit makes managed: none
    class p2_plain_target {
        tracked_ptr<int> _owner;
        M2Fixed* _fixed = nullptr;
    };

    struct p2_void {
        tracked_ptr<int> owner;
        const void* object = nullptr;   // expect: P2: a void* beside a tracked owner
    };

    struct p2_context {
        void* context = nullptr;   // expect: P2: a void* alone
    };

    // an interface value's object zeroed by a volatile store, as MIXINS 8 asks: none
    class p2_void_zeroed {
    public:
        ~p2_void_zeroed() {
            *(void* volatile*)&_object = nullptr;
        }

    private:
        tracked_ptr<const int> _owner;
        void* _object = nullptr;
    };

    // a destructor zeroing through a helper it hands the field to: none
    inline void escape_zero(const char*& p) noexcept {
        *(const char* volatile*)&p = nullptr;
    }
    class p2_helper_zeroed {
    public:
        ~p2_helper_zeroed() {
            escape_zero(_begin);
        }

    private:
        string _owner;
        const char* _begin = nullptr;
    };

    // the same through a helper whose body lies in no unit: whether it zeroes, undecided
    void escape_zero_remote(const char*& p) noexcept;
    class p2_remote_zeroed {   // expect: P2: undecided, the helper's body in no unit
    public:
        ~p2_remote_zeroed() {
            escape_zero_remote(_begin);
        }

    private:
        string _owner;
        const char* _begin = nullptr;
    };

    // the raw addresses in a non-public base, the tracked word in the class
    struct P2Bounds {
        const char* _begin = nullptr;
        const char* _end = nullptr;
    };
    class p2_derived : P2Bounds {   // expect: P2: the base's bounds
        string _owner;
    };

    // a class template's iterator zeroing its pointer through a cast to `const void* volatile*` (core's
    // FlatMapIterator form), and through its own type's volatile pointer (slice's form): none; the same template not
    // zeroing it: listed (instantiated in src/escape.cxx)
    template<class K>
    class P2VoidCastIter {
    public:
        using iterator_category = std::forward_iterator_tag;
        P2VoidCastIter() noexcept = default;
        ~P2VoidCastIter() noexcept {
            *(const void* volatile*)&_k = nullptr;
        }

    private:
        const K* _k = nullptr;
    };
    template<class K>
    class P2OwnCastIter {
    public:
        using iterator_category = std::forward_iterator_tag;
        ~P2OwnCastIter() noexcept {
            *(const K* volatile*)&_k = nullptr;
        }

    private:
        const K* _k = nullptr;
    };
    // a slice's form, a class template beside its owner zeroing its bounds, instantiated without its destructor
    // (src/escape.cxx: a sizeof): none, neither in the template nor in the instantiation
    template<class T, class D>
    struct P2SliceBase {
    };
    template<class T>
    class p2_slice_like
    : public P2SliceBase<T, p2_slice_like<T>> {
    public:
        ~p2_slice_like() noexcept {
            *(T* volatile*)&_begin = nullptr;
            *(T* volatile*)&_end = nullptr;
        }

    private:
        tracked_ptr<const void> _object;
        T* _begin = nullptr;
        T* _end = nullptr;
    };
    // an iterator over any position type, its position a raw pointer only in the instantiation (src/escape.cxx:
    // `const int*`), not zeroed: listed from the instantiation (ranges' BasicConstIterator form)
    template<class It>
    class P2PositionIter {   // expect: P2: the instantiation's raw position
    public:
        using iterator_category = std::forward_iterator_tag;

    private:
        It _current{};
    };
    template<class K>
    class P2UnzeroedIter {   // expect: P2: a template iterator, not zeroed
    public:
        using iterator_category = std::forward_iterator_tag;
        ~P2UnzeroedIter() noexcept {
        }

    private:
        const K* _k = nullptr;
    };

    // ---- S4 -------------------------------------------------------------------------------------------------------
    pair<string, string> split_pair(string_view text);   // expect: S4: the name says pieces
    vector<string> lines(const string& text);            // expect: S4, S2: the name says pieces
    inline optional<string> first_word(string_view text) {   // expect: S4, V7: the body takes substr of the text
        return string(text.substr(0, text.find(' ')));
    }
    vector<string> repeated(string_view text, int n);     // no piece: none
}
