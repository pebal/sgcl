// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit of the escape codes' public header,
// sgcl/fixture/escape.hxx, holding the bodies H3, K3, K4 and E5 read, the records M2 and P2 need managed, and K2's
// functions, which K2 reads in src/ alone: a secret's bytes in a std::vector or std::string local grown piece by
// piece (push_back, append, +=, resize, insert), or in a heap state made with new and freed unzeroed. A local
// reserved once at its final size, a secret_bytes local and a local that provably takes no secret byte are none.
// Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/escape.hxx"

#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace sgcl::fixture {
    // ---- H3 -------------------------------------------------------------------------------------------------------
    struct EscapeState {
        int n = 0;
    };

    void escape_held(const tracked_ptr<EscapeState>& s) {
        if (!s) {
            throw std::logic_error("an empty handle");
        }
    }

    int empty_handle::size() const {   // expect: H3: the state read first
        return _s->n;
    }

    int empty_handle::tested() const {
        if (!_s) {
            throw std::logic_error("an empty handle");
        }
        return _s->n;
    }

    int empty_handle::held_first() const {
        escape_held(_s);
        return _s->n;
    }

    int empty_handle::bool_first() const {
        if (!*this) {
            throw std::logic_error("an empty handle");
        }
        return _s->n;
    }

    int empty_handle::through_private() const {
        return _get() + 1;
    }

    int empty_handle::through_tested() const {
        if (_s == nullptr) {
            throw std::logic_error("an empty handle");
        }
        return _get();
    }

    int empty_handle::_get() const {   // expect: H3: reached untested from through_private
        return _s->n;
    }

    async::task<int> empty_handle::_co_count(tracked_ptr<EscapeState> s) {
        co_return s->n;
    }

    async::task<int> empty_handle::_co_fail() {
        throw std::logic_error("an empty handle");
        co_return 0;
    }

    made_handle::made_handle()
    : _s(make_tracked<EscapeState>()) {
    }

    int made_handle::size() const {
        return _s->n;
    }

    deleg_handle::deleg_handle(int n)
    : _s(make_tracked<EscapeState>()) {
        _s->n = n;
    }

    int deleg_handle::size() const {
        return _s->n;
    }

    int copied_handle::size() const {
        return _s->n;
    }

    int remote_handle::size() const {   // expect: H3: undecided, the target constructor's body in no unit
        return _s->n;
    }

    async::task<int> escape_co_b(tracked_ptr<EscapeState> s) {
        co_return s->n;
    }

    async::task<int> escape_co_a(tracked_ptr<EscapeState> s) {
        co_return co_await escape_co_b(s);
    }

    async::task<int> depth_handle::_co_size(tracked_ptr<EscapeState> s) {
        co_return co_await escape_co_a(s);
    }

    async::task<int> depth2_handle::_co_size(tracked_ptr<EscapeState> s) {
        co_return co_await escape_co_a(s);
    }

    async::task<int> chain_handle::_co_inner(tracked_ptr<EscapeState> s) {
        co_return s->n;
    }

    async::task<int> chain_handle::_co_outer(tracked_ptr<EscapeState> s) {
        co_return co_await _co_inner(s);
    }

    static int escape_read(const tracked_ptr<EscapeState>& s) {   // expect: H3: a helper reached untested
        return s->n;
    }

    int misc_handle::by_helper() const {
        return escape_read(_s);
    }

    int misc_handle::by_lambda() const {
        auto f = [this] {
            return _s->n;
        };
        return f();
    }

    int misc_handle::counted() const {   // expect: H3: its own row, and reached from the inline wrapped
        return _s->n;
    }

    // ---- K3 -------------------------------------------------------------------------------------------------------
    struct KeepsState {
        crypto::secret_text password;            // expect: K3: close resets neither it
        crypto::secret_bytes key;                // reset by close
        optional<crypto::secret_text> token;     // reset by a helper close calls
    };

    void drop_token(KeepsState& s) {
        s.token.reset();
    }

    keeps_key::keeps_key()
    : _s(make_tracked<KeepsState>()) {
    }

    void keeps_key::close() {
        _s->key = crypto::secret_bytes();
        drop_token(*_s);
    }

    struct HandsState {
        crypto::secret_bytes key;   // expect: K3: undecided, the state handed to a body in no unit
    };

    void hand_off(HandsState& s);   // its body lies in no unit

    hands_key::hands_key()
    : _s(make_tracked<HandsState>()) {
    }

    void hands_key::close() {
        hand_off(*_s);
    }

    struct DropState {
        crypto::secret_bytes key;   // expect: K3: the state dropped whole, kept past close()
    };

    drop_key::drop_key()
    : _s(make_tracked<DropState>()) {
    }

    void drop_key::close() {
        _s = tracked_ptr<DropState>();
    }

    struct K3GateState {
        crypto::secret_bytes key;
        K3Gate gate;
        void wipe() noexcept {
            crypto::secret_bytes gone = std::move(key);
        }
    };

    k3_gate_key::k3_gate_key()
    : _s(make_tracked<K3GateState>()) {
    }

    void k3_gate_key::close() noexcept {
        k3_close_keys(*_s);
    }

    struct K3SwapState {
        std::vector<crypto::secret_bytes> keys;   // expect: M1: a std::vector in a managed state (no K3: swapped out)
    };

    k3_swap_key::k3_swap_key()
    : _s(make_tracked<K3SwapState>()) {
    }

    void k3_swap_key::close() noexcept {
        std::vector<crypto::secret_bytes>().swap(_s->keys);
    }

    struct K3LaterState {
        crypto::secret_bytes key;   // expect: K3: undecided, the lambda handed to a gate's close in no unit
        K3Gate gate;
        void wipe() noexcept {
            crypto::secret_bytes gone = std::move(key);
        }
    };

    k3_later_key::k3_later_key()
    : _s(make_tracked<K3LaterState>()) {
    }

    void k3_later_key::close() noexcept {
        k3_close_later(*_s);
    }

    struct OpenState {
        crypto::secret_text password;   // expect: K3: no close()
    };

    open_key::open_key()
    : _s(make_tracked<OpenState>()) {
    }

    // ---- K4 -------------------------------------------------------------------------------------------------------
    struct KeyHolderState {
        crypto::secret_bytes key;   // expect: K3: no close()
    };

    key_holder::key_holder()
    : _s(make_tracked<KeyHolderState>()) {
    }

    string key_holder::to_pem() const {
        return string(_s->key.size(), 'x');
    }

    crypto::secret_bytes key_holder::to_string() const {
        return _s->key.clone();
    }

    crypto::secret_text key_holder::to_text() const {
        return crypto::secret_text(_s->key.clone());
    }

    string key_holder::to_display() const {
        return string("a key");
    }

    // ---- E5 -------------------------------------------------------------------------------------------------------
    int e5_value::checked() const {
        if (_v == 0) {
            throw std::logic_error("an empty value");
        }
        return _v;
    }

    int e5_value::sized() const {
        if (_v < 0) {
            throw std::length_error("too long");
        }
        return _v;
    }

    static int e5_in_range(int v) {
        if (v > 9) {
            throw std::out_of_range("past the end");
        }
        return v;
    }

    static int e5_valid(int v) {
        if (v < 0) {
            throw std::invalid_argument("negative");
        }
        return v;
    }

    int e5_twice::both() const {
        return e5_in_range(_v) + e5_valid(_v);
    }

    // ---- M2 and P2: the records made managed --------------------------------------------------------------------
    void escape_make() {
        tracked_ptr<M2Record> r = make_tracked<M2Record>();
        tracked_ptr<P2Target> t = make_tracked<P2Target>();
        tracked_ptr<M2Templ<M2Fixed>> m = make_tracked<M2Templ<M2Fixed>>();
        tracked_ptr<M2Outer> o = make_tracked<M2Outer>();
        (void)r;
        (void)t;
        (void)m;
        (void)o;
        P2VoidCastIter<int> void_cast;
        P2OwnCastIter<int> own_cast;
        P2UnzeroedIter<int> unzeroed;
        P2PositionIter<const int*> position;
        (void)position;
        (void)void_cast;
        (void)own_cast;
        (void)unzeroed;
    }
    static_assert(sizeof(p2_slice_like<char>) > 0);   // the class instantiated, its destructor not


    // ---- K2 -------------------------------------------------------------------------------------------------------
    // a std::string local that takes a password's characters one at a time
    std::string k2_push(const crypto::secret_text& password) {
        std::string out;
        for (char c : password.as_string_view()) {
            out.push_back(c);   // expect: K2: grows in a loop
        }
        return out;
    }

    // a K1-named value: the wire takes the passphrase, then grows
    void k2_append(std::string_view passphrase, std::string& wire) {
        wire += passphrase;
        wire += "\r\n";   // expect: K2: grows after taking it
    }

    // a vector resized past the secret bytes it took
    std::vector<unsigned char> k2_resize(const crypto::secret_bytes& key) {
        std::vector<unsigned char> v(key.size());
        for (size_t i = 0; i < key.size(); ++i) {
            v[i] = (unsigned char)key.as_span()[i];
        }
        v.resize(v.size() + 16);   // expect: K2: grows after taking them
        return v;
    }

    // reserved once at its final size before the first write, never grown past it: none
    std::string k2_reserved(const crypto::secret_text& password) {
        std::string s;
        s.reserve(password.size() + 2);
        s.append(password.as_string_view());
        s.append("\r\n");
        return s;
    }

    // a secret_bytes local: the form that zeroes itself, none
    crypto::secret_bytes k2_secret_local(const crypto::secret_text& password) {
        crypto::secret_bytes b(password.size());
        for (size_t i = 0; i < password.size(); ++i) {
            b.as_span()[i] = password.as_span()[i];
        }
        return b;
    }

    // a local that provably takes no secret byte: none
    std::string k2_no_secret(const crypto::secret_text& password) {
        std::string s;
        for (int i = 0; i < 3; ++i) {
            s.push_back('x');
        }
        return password.size() == 0 ? s : s + "!";
    }

    // a heap state made with new, taking the secret's bytes, freed unzeroed
    struct K2Block {
        unsigned char bytes[64] = {};
        size_t n = 0;
    };

    size_t k2_heap(const crypto::secret_bytes& key) {
        K2Block* b = new K2Block;
        b->n = key.size() < 64 ? key.size() : 64;
        for (size_t i = 0; i < b->n; ++i) {
            b->bytes[i] = (unsigned char)key.as_span()[i];   // expect: K2: a heap state freed unzeroed
        }
        size_t n = b->n;
        delete b;
        return n;
    }

    // heap arrays of bytes: new[] and make_unique<T[]>, freed unzeroed
    size_t k2_new_array(const crypto::secret_bytes& key) {
        unsigned char* b = new unsigned char[key.size()];
        for (size_t i = 0; i < key.size(); ++i) {
            b[i] = (unsigned char)key.as_span()[i];   // expect: K2: a heap array freed unzeroed
        }
        size_t n = key.size();
        delete[] b;
        return n;
    }

    size_t k2_unique_array(const crypto::secret_bytes& key) {
        auto b = std::make_unique<unsigned char[]>(key.size());
        for (size_t i = 0; i < key.size(); ++i) {
            b[i] = (unsigned char)key.as_span()[i];   // expect: K2: a unique_ptr<T[]> freed unzeroed
        }
        return key.size();
    }

    // the same zeroed before the free: none
    void secure_zero_bytes(void* p, size_t n) noexcept;   // its body lies in no unit
    size_t k2_zeroed_array(const crypto::secret_bytes& key) {
        unsigned char* b = new unsigned char[key.size()];
        for (size_t i = 0; i < key.size(); ++i) {
            b[i] = (unsigned char)key.as_span()[i];
        }
        size_t n = key.size();
        secure_zero_bytes(b, n);
        delete[] b;
        return n;
    }

    // a local record holding a growing buffer, handed the bytes and then grown
    struct K2Writer {
        std::vector<unsigned char> out;
        void put(std::span<const std::byte> bytes) {
            for (auto c : bytes) {
                out.push_back((unsigned char)c);
            }
        }
        void put_byte(unsigned char c) {
            out.push_back(c);
        }
    };

    std::vector<unsigned char> k2_writer(const crypto::secret_bytes& key) {
        K2Writer w;
        w.put(key.as_span());
        w.put_byte(0);   // expect: K2: a record holding a growing buffer
        return w.out;
    }

    // a record whose constructor keeps the password in a secret form and the other text in a string, and whose
    // non-const call grows only the string (net's Socks5Handshake form): none
    class K2Handshake {
    public:
        K2Handshake(std::string request, std::string_view password) noexcept
        : _request(std::move(request))
        , _password(password) {
        }
        bool feed(const unsigned char* p, size_t n) noexcept {
            _reply.append(reinterpret_cast<const char*>(p), n);
            return _reply.size() > 4;
        }

    private:
        std::string _request;
        std::string _reply;
        crypto::secret_text _password;
    };

    size_t k2_handshake(std::string request, const crypto::secret_text& password, const unsigned char* in, size_t n) {
        K2Handshake h(std::move(request), password.as_string_view());
        size_t i = 0;
        while (i < n && !h.feed(in + i, 1)) {
            ++i;
        }
        return i;
    }

    // a record keeping the password in a secret form that a later call copies into its growing request: listed
    class K2Login {
    public:
        explicit K2Login(std::string_view password)
        : _password(password) {
        }
        void build() {
            _request += _password.as_string_view();
        }
        void add(char c) {
            _request.push_back(c);
        }

    private:
        crypto::secret_text _password;
        std::string _request;
    };

    size_t k2_login(const crypto::secret_text& password) {
        K2Login l(password.as_string_view());
        l.build();
        l.add('\n');   // expect: K2: a record holding a growing buffer, its secret member copied into it
        return 0;
    }

    // a record whose constructor keeps a pointer to the secret's characters and whose later call copies them into
    // its growing text (openpgp's Verifier form): its calls read with what the constructor left in its members, listed
    class K2Keeper {
    public:
        K2Keeper(const char* p, size_t n) noexcept
        : _p(p)
        , _n(n) {
        }
        void add() {
            _text.append(_p, _n);
        }

    private:
        const char* _p;
        size_t _n;
        std::string _text;
    };

    size_t k2_keeper(const crypto::secret_text& password) {
        K2Keeper k(password.as_string_view().data(), password.as_string_view().size());
        for (int i = 0; i < 2; ++i) {
            k.add();   // expect: K2: a record holding a growing buffer, through the pointer its constructor kept
        }
        return 0;
    }

    // a piece cut from a secret's text (a user name before the token): it may be the secret, undecided
    std::string k2_cut(const crypto::secret_text& response) {
        std::string_view r = response.as_string_view();
        std::string user;
        for (size_t i = 0; i < r.size() && r[i] != ','; ++i) {
            user += r.substr(i, 1);   // expect: K2: undecided, a piece cut from the secret
        }
        return user;
    }

    // a member of this that takes a password, then grows
    struct K2Session {
        std::string _buf;
        void login(const crypto::secret_text& password);
    };

    void K2Session::login(const crypto::secret_text& password) {
        _buf += password.as_string_view();
        _buf += "\r\n";   // expect: K2: a member
    }

    // a local record owning heap state its destructor does not zero, handed the bytes
    struct K2Box {
        std::unique_ptr<K2Block> block = std::make_unique<K2Block>();
        void fill(std::span<const std::byte> bytes) {
            for (size_t i = 0; i < bytes.size() && i < 64; ++i) {
                block->bytes[i] = (unsigned char)bytes[i];
            }
        }
    };

    size_t k2_box(const crypto::secret_bytes& key) {
        K2Box box;
        box.fill(key.as_span());   // expect: K2: a record owning heap state
        return key.size();
    }

    // a function's result computed from the key (a MAC, its body in no unit): it may hold the bytes, undecided
    std::string escape_mac_hex(const crypto::secret_bytes& key, std::string_view msg);
    std::string k2_mac(const crypto::secret_bytes& key, std::string_view msg) {
        std::string out = escape_mac_hex(key, msg);   // expect: K6: named as a coder (hex), its body in no unit
        out += "\r\n";   // expect: K2: undecided, a call's result
        return out;
    }

    // a buffer filled and grown before the request took the password: nothing secret in it then, none
    struct K2Request {
        std::string h;
        void set(std::string_view v) {
            h = std::string(v);
        }
        std::string get() const {
            return h;
        }
    };

    std::string k2_order(K2Request& r, const crypto::secret_text& password) {
        std::string a = r.get();
        std::string p;
        p = a;
        p += "x";
        r.set(password.as_string_view());
        return p;
    }

    // a parser's token, a record K1's vocabulary names: no secret, none
    struct K2Lexer {
        struct Tok {
            int kind = 0;
        };
        Tok token;
        bool next();
    };

    std::vector<int> k2_lexer(K2Lexer& lex) {
        std::vector<int> kinds;
        while (lex.next()) {
            kinds.push_back(lex.token.kind);
        }
        return kinds;
    }

    // a vector of keys that zero themselves: its growth moves their words, none
    std::vector<crypto::secret_bytes> k2_keys(const crypto::secret_bytes& key) {
        std::vector<crypto::secret_bytes> keys;
        keys.push_back(key.clone());
        keys.push_back(key.clone());
        return keys;
    }

    // a vector of records whose destructor zeroes what they hold: a growth destroys the old elements, which zero
    // their bytes; none
    struct K2Key {
        unsigned char bytes[32] = {};
        K2Key() = default;
        K2Key(const K2Key& o) {
            for (int i = 0; i < 32; ++i) {
                bytes[i] = o.bytes[i];
            }
        }
        ~K2Key() {
            secure_zero_bytes(bytes, sizeof bytes);
        }
    };

    std::vector<K2Key> k2_records(const crypto::secret_bytes& key) {
        std::vector<K2Key> keys;
        K2Key k;
        for (size_t i = 0; i < 32 && i < key.size(); ++i) {
            k.bytes[i] = (unsigned char)key.as_span()[i];
        }
        keys.push_back(k);
        keys.push_back(k);
        return keys;
    }
}
