//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The readers that fill a container of the program's own through core's take
// (package 1564). A set, a sequence, an immutable sequence, a list built by
// push_front or a range made by its constructor from two iterators is filled
// by core once its elements are read apart: core's take empties it (its
// clear) and adds each element (its insert or push_back), or builds a new
// container apart (its default constructor, its adds) and assigns it over the
// one the reader fills. Each of those calls is the program's code, and it may
// empty the optional or switch the variant that holds the container: the
// container is destroyed in its holder's storage. A reader that let core go
// on had core add into, or assign over, the destroyed container. The readers
// take core's checked form (take_checked), their test of the place after each
// of the program's calls, and end the read with the std::logic_error of a
// place gone (DESIGN 1514); a map of the program's own is filled by
// take_entries, whose key callback throws where the map is gone, before the
// first key as well (the map's default constructor).
//
// The registry: each container marks itself dead in its destructor and counts
// every operation asked of it once dead, touching nothing else of itself;
// the program's code that fires is chosen among the container's own calls
// (its constructor, its clear, its first and its last add) from a read that
// fires nothing.
#include <tests/common/small_stack.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/xml.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace readers_checked {
    // the typed walks by frames from their first level (true), or by calls
    // for their first 32 levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADull;
    constexpr int64_t First = 1000;   // the first element's value
    constexpr size_t Count = 6;       // the elements of each container

    // The program's calls on a container, as the registry logs them
    enum class op : uint8_t { ctor, copy, clear, add, assign };

    // The state of one run, plain data of the test's own
    struct state {
        int dead = 0;            // operations asked of a destroyed container
        int fired = 0;           // the holder emptied
        bool armed = false;
        bool logging = false;
        int calls = 0;           // the containers' calls since the read began
        int fire_at = 0;         // the call that empties the holder (0: none)
        int throw_at = 0;        // the call that throws instead (0: none)
        int logged = 0;
        op log[512] = {};
        void* root = nullptr;    // the value being read, given to its tag's setter
        size_t root_size = 0;
        void (*empty)(void*) = nullptr;
    };

    state rc;

    struct thrown : std::runtime_error {
        thrown() : std::runtime_error("the program's add threw") {}
    };

    // A call of the program's own container: logged in a read that fires
    // nothing, and the holder emptied (or an exception thrown) at the call
    // chosen
    void program_code(op k) {
        ++rc.calls;
        if (rc.logging && rc.logged < int(std::size(rc.log))) {
            rc.log[rc.logged++] = k;
        }
        if (rc.armed && rc.calls == rc.throw_at) {
            rc.armed = false;
            throw thrown();
        }
        if (rc.armed && rc.calls == rc.fire_at && rc.root) {
            rc.armed = false;
            ++rc.fired;
            rc.empty(rc.root);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // A container made as its holder's own value (an optional's emplace, a
    // variant's alternative, the value read before its tag's setter ran) is
    // under construction there: its constructor is logged as no moment to
    // fire at, which only core's own containers (a container built apart, a
    // map built apart) are
    op made_at(const void* self) {
        const char* r = static_cast<const char*>(rc.root);
        const char* q = static_cast<const char*>(self);
        return !r || (q >= r && q < r + rc.root_size) ? op::copy : op::ctor;
    }

    // Each container marks itself dead in its destructor (a volatile store,
    // kept in Release) and counts an operation asked of it once dead
    struct marked {
        uint64_t magic = Alive;

        marked() = default;
        marked(const marked&) = default;
        marked& operator=(const marked&) = default;
        ~marked() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        bool alive() const noexcept {
            if (magic != Alive) {
                ++rc.dead;
                return false;
            }
            return true;
        }
    };

    // What every container shares: its elements, read by begin() and end()
    template<class E, class D>
    struct base : marked {
        using value_type = E;
        sgcl::vector<E> items;

        base() {
            program_code(made_at(this));
        }
        base(const base& o) : marked(), items(o.alive() ? o.items : sgcl::vector<E>()) {
            program_code(op::copy);
        }
        base& operator=(const base& o) {
            if (alive() && o.alive()) {
                items = o.items;
                program_code(op::assign);
            }
            return *this;
        }
        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const E* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const E* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
    };

    // a set: key_type, an insert of no result, a clear (take in place)
    template<class E>
    struct cset : base<E, cset<E>> {
        using key_type = E;
        void insert(E&& e) {
            if (this->alive()) {
                this->items.push_back(std::move(e));
                program_code(op::add);
            }
        }
        void clear() {
            if (this->alive()) {
                this->items.clear();
                program_code(op::clear);
            }
        }
    };

    // a sequence with a push_back of no result and no clear (built apart)
    template<class E>
    struct cvec : base<E, cvec<E>> {
        void push_back(E&& e) {
            if (this->alive()) {
                this->items.push_back(std::move(e));
                program_code(op::add);
            }
        }
    };

    // an immutable sequence: push_back gives the new version (built apart)
    template<class E>
    struct cimm : base<E, cimm<E>> {
        cimm push_back(E&& e) const {
            cimm n;
            if (this->alive()) {
                n.items = this->items;
                n.items.push_back(std::move(e));
                program_code(op::add);
            }
            return n;
        }
    };

    // an immutable list: push_front gives the new version (built apart)
    template<class E>
    struct clist : base<E, clist<E>> {
        clist push_front(E&& e) const {
            clist n;
            if (this->alive()) {
                n.items.push_back(std::move(e));
                for (const E& x : this->items) {
                    n.items.push_back(x);
                }
                program_code(op::add);
            }
            return n;
        }
    };

    // a sequence with a clear and a push_back that gives the new version:
    // core's take builds it apart; core's read_elements built it apart too
    // since DESIGN 1568 (on b233a9cd7 it filled it in place, the result
    // assigned into the container at once: core list C13)
    template<class E>
    struct cvpc : base<E, cvpc<E>> {
        cvpc push_back(E&& e) const {
            cvpc n;
            if (this->alive()) {
                n.items = this->items;
                n.items.push_back(std::move(e));
                program_code(op::add);
            }
            return n;
        }
        void clear() {
            if (this->alive()) {
                this->items.clear();
                program_code(op::clear);
            }
        }
    };

    // a set with a clear and an insert that gives the new version: core's
    // read_elements builds it apart as cvpc (the a2 form, DESIGN 1568)
    template<class E>
    struct cvic : base<E, cvic<E>> {
        using key_type = E;
        cvic insert(E&& e) const {
            cvic n;
            if (this->alive()) {
                n.items = this->items;
                n.items.push_back(std::move(e));
                program_code(op::add);
            }
            return n;
        }
        void clear() {
            if (this->alive()) {
                this->items.clear();
                program_code(op::clear);
            }
        }
    };

    // a sequence in place, the std::vector shape: a push_back of no result
    // and a clear (ValueOps::in_place): core's read_elements leaves the point
    // after its clear and each add to the reader's more() (DESIGN 1568)
    template<class E>
    struct cvv : base<E, cvv<E>> {
        void push_back(E&& e) {
            if (this->alive()) {
                this->items.push_back(std::move(e));
                program_code(op::add);
            }
        }
        void clear() {
            if (this->alive()) {
                this->items.clear();
                program_code(op::clear);
            }
        }
    };

    struct psub;

    // the same of pointers, whatever E the matrix names: a sequence the
    // readers' frames read by its index, a program's own as the library's
    // and std's (its place found again after its clear and each add, DESIGN
    // 1568 round 2)
    template<class E>
    struct cvp : base<tracked_ptr<psub>, cvp<E>> {
        void push_back(tracked_ptr<psub>&& e) {
            if (this->alive()) {
                this->items.push_back(std::move(e));
                program_code(op::add);
            }
        }
        void clear() {
            if (this->alive()) {
                this->items.clear();
                program_code(op::clear);
            }
        }
    };

    // a map of text keys: built apart and assigned whole (take_entries)
    template<class V>
    struct cmap : marked {
        using key_type = string;
        using mapped_type = V;
        using value_type = std::pair<string, V>;
        sgcl::vector<value_type> items;

        cmap() {
            program_code(made_at(this));
        }
        cmap(const cmap& o) : marked(), items(o.alive() ? o.items : sgcl::vector<value_type>()) {
            program_code(op::copy);
        }
        cmap& operator=(const cmap& o) {
            if (alive() && o.alive()) {
                items = o.items;
                program_code(op::assign);
            }
            return *this;
        }
        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const value_type* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const value_type* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
        void insert_or_assign(string&& k, V&& v) {
            if (alive()) {
                items.push_back(value_type(std::move(k), std::move(v)));
                program_code(op::add);
            }
        }
    };

    // ------------------------------------------------------------ elements

    // protobuf's elements: a message (its elements read apart, one that holds
    // a message by frames) and a message of one number (read as core adds it)
    struct psub {
        int64_t x = 0;

        void describe(field_list& f) {
            f.add("x", x).number(1);
        }
    };

    struct pel {
        int64_t a = 0;
        psub s;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("s", s).number(2);
        }
    };

    // a message of one number, read as core adds it (no frame): written of
    // 64 bits, the last element past 32 bits, and read into one of 32, so
    // that the read fails at the last element, after the others were added
    struct sel64 {
        int64_t a = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
        }
    };

    struct sel32 {
        int32_t a = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
        }
    };

    template<class E>
    E element(size_t i) {
        if constexpr (std::is_same_v<E, int64_t>) {
            return First + int64_t(i);
        } else if constexpr (std::is_same_v<E, sel64>) {
            return sel64{i + 1 == Count ? int64_t(1) << 40 : First + int64_t(i)};
        } else if constexpr (std::is_same_v<E, sel32>) {
            return sel32{int32_t(First) + int32_t(i)};
        } else if constexpr (std::is_same_v<E, tracked_ptr<psub>>) {
            tracked_ptr<psub> q = make_tracked<psub>();
            q->x = int64_t(i);
            return q;
        } else {
            return pel{First + int64_t(i), psub{int64_t(i)}};
        }
    }

    // ------------------------------------------------------------ holders

    struct other {
        int64_t z = 0;

        void describe(field_list& f) {
            f.add("z", z).number(1);
        }
    };

    template<class C>
    struct box {
        C c;

        void describe(field_list& f) {
            f.add("c", c).number(1);
        }
    };

    // The container one level below an optional (its value), two (the
    // optional's record holds it), two below a variant's alternative
    enum class holder : uint8_t { optional1, optional2, variant2 };

    const char* holder_name(holder h) {
        switch (h) {
            case holder::optional1:
                return "optional one level up";
            case holder::optional2:
                return "optional two levels up";
            default:
                return "variant two levels up";
        }
    }

    template<class C>
    struct r_opt1 {
        int64_t tag = 0;
        std::optional<C> c;
    };

    template<class C>
    struct r_opt2 {
        int64_t tag = 0;
        std::optional<box<C>> b;
    };

    template<class C>
    struct r_var2 {
        int64_t tag = 0;
        sgcl::variant<box<C>, other> b;
    };

    template<class R>
    void empty_holder(void* p) {
        R& r = *static_cast<R*>(p);
        if constexpr (requires { r.c.reset(); }) {
            r.c.reset();
        } else if constexpr (requires { r.b.reset(); }) {
            r.b.reset();
        } else {
            r.b = other{7};
        }
    }

    // the tag read first, through a setter that is given the value being
    // read and keeps it (the program's code given its parent earlier)
    template<class R>
    void set_tag(R& r, int64_t v) {
        r.tag = v;
        rc.root = &r;
        rc.root_size = sizeof(R);
        rc.empty = &empty_holder<R>;
    }

    template<class R>
    mapper<R> root_mapper() {
        auto tag = [](const R& r) { return r.tag; };
        if constexpr (requires(R r) { r.c; }) {
            return mapper<R>({{"tag", set_tag<R>, tag, field_options{.number = 1}}, {"c", &R::c, &R::c, field_options{.number = 2}}});
        } else if constexpr (requires(R r) { r.b.has_value(); }) {
            return mapper<R>({{"tag", set_tag<R>, tag, field_options{.number = 1}}, {"b", &R::b, &R::b, field_options{.number = 2}}});
        } else {
            return mapper<R>({{"tag", set_tag<R>, tag, field_options{.number = 1}},
                              {"b", &R::b, &R::b, field_options{.names = {"box", "other"}, .tag = "kind", .number = 2, .oneof = {2, 3}}}});
        }
    }

    template<class R>
    mapper_view<R> root_view() {
        auto tag = [](const R& r) { return r.tag; };
        if constexpr (requires(R r) { r.c; }) {
            return mapper_view<R>({{"tag", tag, field_options{.number = 1}}, {"c", &R::c, field_options{.number = 2}}});
        } else if constexpr (requires(R r) { r.b.has_value(); }) {
            return mapper_view<R>({{"tag", tag, field_options{.number = 1}}, {"b", &R::b, field_options{.number = 2}}});
        } else {
            return mapper_view<R>({{"tag", tag, field_options{.number = 1}},
                                   {"b", &R::b, field_options{.names = {"box", "other"}, .tag = "kind", .number = 2, .oneof = {2, 3}}}});
        }
    }

    template<class C>
    void fill(C& c, size_t n) {
        using E = typename C::value_type;
        for (size_t i = 0; i < n; ++i) {
            if constexpr (requires { typename C::mapped_type; }) {
                c.items.push_back(typename C::value_type(string("k" + std::to_string(10 + i)), element<typename C::mapped_type>(i)));
            } else {
                c.items.push_back(element<E>(i));
            }
        }
    }

    template<class R, class C>
    R make_root(size_t n) {
        R r;
        r.tag = 3;
        C c;
        fill(c, n);
        if constexpr (requires { r.c; }) {
            r.c = c;
        } else {
            r.b = box<C>{c};
        }
        return r;
    }

    enum class reader : uint8_t { parse, as, decode, xml_parse, pb_decode, pb_from_json };

    const char* reader_name(reader w) {
        switch (w) {
            case reader::parse:
                return "json::parse";
            case reader::as:
                return "json::as";
            case reader::decode:
                return "cbor::decode";
            case reader::xml_parse:
                return "xml::parse";
            case reader::pb_decode:
                return "protobuf::decode";
            default:
                return "protobuf::from_json";
        }
    }

    struct outcome {
        int dead = 0;
        int fired = 0;
        bool ok = false;       // read without an error
        bool logic = false;    // the gone holder's std::logic_error
        bool threw = false;    // the program's own exception, come through
        bool other = false;    // another exception
        std::string what;
    };

    // Which of the container's calls fires: chosen in the log of a read that
    // fires nothing
    enum class moment : uint8_t { ctor, clear, first_add, last_add, last_ctor };

    const char* moment_name(moment m) {
        switch (m) {
            case moment::ctor:
                return "its constructor";
            case moment::clear:
                return "its clear";
            case moment::first_add:
                return "its first add";
            case moment::last_ctor:
                return "its last constructor";
            default:
                return "its last add";
        }
    }

    // The call of the log a moment names, 1-based (0: none in this read).
    // The adds are core's take's (the elements are read apart, never into the
    // container); the constructor is the last one before the first add, or
    // before the last assignment where nothing is added
    int call_of(moment m) {
        int first_add = 0;
        int last_add = 0;
        int clear = 0;
        int last_assign = 0;
        for (int i = 0; i < rc.logged; ++i) {
            const op k = rc.log[i];
            if (k == op::add) {
                if (!first_add) {
                    first_add = i + 1;
                }
                last_add = i + 1;
            } else if (k == op::clear) {
                clear = i + 1;
            } else if (k == op::assign) {
                last_assign = i + 1;
            }
        }
        switch (m) {
            case moment::first_add:
                return first_add;
            case moment::last_add:
                return last_add != first_add ? last_add : 0;
            case moment::clear:
                return clear;
            case moment::last_ctor:
                for (int i = rc.logged; i > 0; --i) {
                    if (rc.log[i - 1] == op::ctor) {
                        return i;
                    }
                }
                return 0;
            default: {
                const int before = first_add ? first_add : last_assign;
                for (int i = before - 1; i > 0; --i) {
                    if (rc.log[i - 1] == op::ctor) {
                        return i;
                    }
                }
                return 0;
            }
        }
    }

    // The value of type RS (its container CS) written, read as R (its
    // container C): the same type but where a failure is wanted
    template<class R, class C, class RS = R, class CS = C>
    outcome run(reader w, moment m, size_t n, bool throwing = false) {
        outcome o;
        off_frame([&] {
            std::string text;
            json doc;
            std::vector<byte> bytes;
            std::vector<byte> wire;
            std::string xtext;
            {
                const RS src = make_root<RS, CS>(n);
                const mapper_view<RS> v = root_view<RS>();
                if (w == reader::parse || w == reader::as) {
                    text = std::string(value_of(json::stringify(src, v)).as_string_view());
                    doc = value_of(json::parse(string_view(text)));
                } else if (w == reader::decode) {
                    auto b = value_of(cbor::encode(src, v));
                    bytes.assign(b.begin(), b.end());
                } else if (w == reader::xml_parse) {
                    xtext = std::string(value_of(xml::stringify("r", src, v)).as_string_view());
                } else if (w == reader::pb_decode) {
                    const vector<byte> b = protobuf::encode(src, v);
                    wire.assign(b.begin(), b.end());
                } else {
                    doc = protobuf::to_json(src, v);
                }
            }
            const mapper<R> mp = root_mapper<R>();
            auto read = [&] {
                std::string error;
                bool ok = false;
                switch (w) {
                    case reader::parse: {
                        auto r = json::parse(string_view(text), mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                    case reader::as: {
                        auto r = doc.as(mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                    case reader::decode: {
                        auto r = cbor::decode(span<const byte>(bytes.data(), bytes.size()), mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                    case reader::xml_parse: {
                        auto r = xml::parse(string_view(xtext), mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                    case reader::pb_decode: {
                        auto r = protobuf::decode(span<const byte>(wire.data(), wire.size()), mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                    default: {
                        auto r = protobuf::from_json(doc, mp);
                        ok = r.has_value();
                        error = r ? std::string() : std::string(r.error().message().as_string_view());
                        break;
                    }
                }
                o.ok = ok;
                o.what = error;
            };
            // a read that fires nothing logs the containers' calls
            rc = state{};
            rc.logging = true;
            read();
            const int at = call_of(m);
            if (std::getenv("READERS_CHECKED_LOG")) {
                std::string calls;
                for (int i = 0; i < rc.logged; ++i) {
                    calls += "ckxaA"[int(rc.log[i])];
                }
                std::fprintf(stderr, "LOG %s %d: %s\n", reader_name(w), at, calls.c_str());
            }
            const std::string dry = std::string(o.ok ? "read" : "refused: ") + o.what + ", " + std::to_string(rc.logged) + " calls";
            o = outcome{};
            rc = state{};
            if (at == 0) {
                o.fired = -1;   // no such call in this read
                o.what = dry;
                return;
            }
            (throwing ? rc.throw_at : rc.fire_at) = at;
            rc.armed = true;
            try {
                read();
            } catch (const thrown& x) {
                o.threw = true;
                o.what = x.what();
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            o.dead = rc.dead;
            o.fired = rc.fired;
            rc = state{};
        });
        collector::force_collect(true);
        return o;
    }

    void report(const std::string& name, const outcome& o) {
        std::fprintf(stderr, "CHECKED %s: fired %d dead %d ok %d logic %d threw %d other %d %s\n", name.c_str(), o.fired, o.dead, int(o.ok), int(o.logic), int(o.threw),
                     int(o.other), o.what.substr(0, 160).c_str());
    }

    // What every case that fires asks: the holder emptied by the program's
    // code, no operation asked of the destroyed container, the read ended by
    // the gone holder's std::logic_error
    bool gone(const outcome& o) {
        return o.fired == 1 && o.dead == 0 && o.logic && !o.other && !o.threw;
    }

    template<class C, class CS = C>
    outcome run_holder(reader w, holder h, moment m, size_t n, bool throwing = false) {
        switch (h) {
            case holder::optional1:
                return run<r_opt1<C>, C, r_opt1<CS>, CS>(w, m, n, throwing);
            case holder::optional2:
                return run<r_opt2<C>, C, r_opt2<CS>, CS>(w, m, n, throwing);
            default:
                return run<r_var2<C>, C, r_var2<CS>, CS>(w, m, n, throwing);
        }
    }

    const std::vector<moment> AllMoments = {moment::ctor, moment::clear, moment::first_add, moment::last_add};

    // What a case asks: emptied (the holder emptied, nothing asked of the
    // destroyed container, entry 1514's std::logic_error) or thrown (the
    // program's own exception come through, nothing asked of a destroyed one)
    template<template<class> class K>
    outcome one(reader w, holder h, moment m, size_t n, bool throwing) {
        if (w == reader::pb_decode || w == reader::pb_from_json) {
            return run_holder<K<pel>>(w, h, m, n, throwing);
        }
        return run_holder<K<int64_t>>(w, h, m, n, throwing);
    }

    // Every reader, holder and moment over the container K of elements of
    // the reader's kind, by frames or by calls; the cases run counted
    template<template<class> class K>
    size_t each(const char* kind, const std::vector<reader>& readers, const std::vector<holder>& holders, bool frames, size_t n,
                const std::vector<moment>& moments = AllMoments, bool throwing = false) {
        size_t cases = 0;
        walks_by_frames hook(frames);
        for (reader w : readers) {
            for (holder h : holders) {
                if (w == reader::xml_parse && h != holder::optional2) {
                    continue;   // a list is a field's element repeated in XML, never an optional's own value; a variant has no form there
                }
                for (moment m : moments) {
                    const std::string name = std::string(reader_name(w)) + (frames ? " frames " : " calls ") + kind + ", " + holder_name(h) + (throwing ? " throws at " : " at ") +
                                             moment_name(m) + " of " + std::to_string(n);
                    const outcome o = one<K>(w, h, m, n, throwing);
                    if (o.fired < 0) {
                        continue;   // no such call: a container with no clear, one built in place with no constructor of core's, one add alone
                    }
                    report(name, o);
                    if (throwing) {
                        EXPECT_TRUE(o.threw && o.dead == 0 && !o.other && !o.logic) << name << ": dead " << o.dead << " " << o.what;
                    } else {
                        EXPECT_TRUE(gone(o)) << name << ": fired " << o.fired << " dead " << o.dead << " ok " << o.ok << " logic " << o.logic << " " << o.what;
                    }
                    ++cases;
                }
            }
        }
        return cases;
    }

    const std::vector<reader> TreeReaders = {reader::parse, reader::as, reader::decode, reader::xml_parse};
    const std::vector<reader> PbReaders = {reader::pb_decode, reader::pb_from_json};
    const std::vector<holder> AllHolders = {holder::optional1, holder::optional2, holder::variant2};
    const std::vector<holder> PbHolders = {holder::optional2};   // a oneof is an optional<variant>, not read here

    // clone of the value of type R (its container C) into a copy of R, whose
    // container is the program's: its code at the moment m empties the copy's
    // holder through the root the copy's tag setter gives (rc.root), as the
    // readers' cases do
    template<class R, class C>
    outcome run_clone(moment m, size_t n) {
        outcome o;
        off_frame([&] {
            const R src = make_root<R, C>(n);
            const mapper<R> mp = root_mapper<R>();
            auto copy_it = [&] {
                const R copy = clone(src, mp);
                o.ok = true;
            };
            rc = state{};
            rc.logging = true;
            copy_it();
            const int at = call_of(m);
            const std::string dry = std::string(o.ok ? "copied" : "not copied") + ", " + std::to_string(rc.logged) + " calls";
            o = outcome{};
            rc = state{};
            if (at == 0) {
                o.fired = -1;   // no such call in this copy
                o.what = dry;
                return;
            }
            rc.fire_at = at;
            rc.armed = true;
            try {
                copy_it();
            } catch (const thrown& x) {
                o.threw = true;
                o.what = x.what();
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            o.dead = rc.dead;
            o.fired = rc.fired;
            rc = state{};
        });
        collector::force_collect(true);
        return o;
    }

    // A case that fires asks gone(); one with no such call is not counted
    size_t asked(const std::string& name, const outcome& o) {
        if (o.fired < 0) {
            return 0;
        }
        report(name, o);
        EXPECT_TRUE(gone(o)) << name << ": fired " << o.fired << " dead " << o.dead << " ok " << o.ok << " logic " << o.logic << " " << o.what;
        return 1;
    }
}

// A set of the program's own (its clear and its insert, core's take in place),
// a sequence with no clear, an immutable sequence, an immutable list and a
// sequence with a clear and a push_back that gives a new one (each built apart:
// its default constructor and its adds), filled by the readers by frames
// through core's take: the program's code at core's constructor, its clear,
// its first and its last add empties the holder. On 361f9c5fc core went on
// adding into, or assigning over, the destroyed container (request
// 01795396591877077000-readers-checked-78679: every built-apart case and the
// set's clear and adds dead 1 to 6, the optional one level up read with no
// error)
TEST(ReadersChecked, TakeOfTheProgramsContainerByFrames) {
    using namespace readers_checked;
    size_t cases = 0;
    cases += each<cset>("a set", TreeReaders, AllHolders, true, Count);
    cases += each<cvec>("a sequence with no clear", TreeReaders, AllHolders, true, Count);
    cases += each<cimm>("an immutable sequence", TreeReaders, AllHolders, true, Count);
    cases += each<clist>("an immutable list", TreeReaders, AllHolders, true, Count);
    cases += each<cvpc>("a sequence whose push_back gives a new one", TreeReaders, AllHolders, true, Count);
    EXPECT_EQ(cases, 150u);
}

// protobuf's decode and from_json, the elements messages that hold a message:
// read apart and moved in by take, by its frames or inside the field's call
TEST(ReadersChecked, TakeOfTheProgramsContainerProtobuf) {
    using namespace readers_checked;
    size_t cases = 0;
    for (bool frames : {false, true}) {
        cases += each<cset>("a set", PbReaders, PbHolders, frames, Count);
        cases += each<cvec>("a sequence with no clear", PbReaders, PbHolders, frames, Count);
        cases += each<cimm>("an immutable sequence", PbReaders, PbHolders, frames, Count);
        cases += each<clist>("an immutable list", PbReaders, PbHolders, frames, Count);
        cases += each<cvpc>("a sequence whose push_back gives a new one", PbReaders, PbHolders, frames, Count);
    }
    EXPECT_EQ(cases, 60u);
}

// The program's add throws at its first and its last call: the exception
// comes through core's checked take and the reader, nothing asked of a
// destroyed container
TEST(ReadersChecked, TakeOfTheProgramsContainerThrows) {
    using namespace readers_checked;
    const std::vector<moment> adds = {moment::first_add, moment::last_add};
    size_t cases = 0;
    cases += each<cset>("a set", TreeReaders, AllHolders, true, Count, adds, true);
    cases += each<cimm>("an immutable sequence", TreeReaders, AllHolders, true, Count, adds, true);
    cases += each<cset>("a set", PbReaders, PbHolders, true, Count, adds, true);
    cases += each<cimm>("an immutable sequence", PbReaders, PbHolders, true, Count, adds, true);
    EXPECT_EQ(cases, 48u);
}

// By the calls' walks core's read_elements fills these (the reader's test in
// each call of its more, DESIGN 1528): a sequence with no clear and an
// immutable sequence at every moment, a set at its clear and its adds
TEST(ReadersChecked, ReadElementsOfTheProgramsContainerByCalls) {
    using namespace readers_checked;
    const std::vector<moment> after_clear = {moment::clear, moment::first_add, moment::last_add};
    size_t cases = 0;
    cases += each<cset>("a set", TreeReaders, AllHolders, false, Count, after_clear);
    cases += each<cvec>("a sequence with no clear", TreeReaders, AllHolders, false, Count);
    cases += each<cimm>("an immutable sequence", TreeReaders, AllHolders, false, Count);
    EXPECT_EQ(cases, 90u);
}

// Core's read_elements by the calls' walks, where on b233a9cd7 it gave the
// reader no point (core list C13): the in-place form built an unused
// container before its clear (a set at core's constructor), the gathered
// form built a list by push_front and assigned it with no point (an
// immutable list), and the in-place form with an add that gives a new
// container (a sequence's push_back, a set's insert: the a2 form) assigned
// it into the container at once. Since DESIGN 1568 read_elements takes the
// reader's test: the in-place form builds nothing apart, the gathered and
// the a2 forms are built apart with the test after every call of the
// program's code. Red on 361f9c5fc and on b233a9cd7 (the set dead 1 in 3 of
// 12 cases a reader, the list in 9 of 9)
TEST(ReadersChecked, ReadElementsWhereCoreGivesNoPoint) {
    using namespace readers_checked;
    size_t cases = 0;
    cases += each<cset>("a set", TreeReaders, AllHolders, false, Count, {moment::ctor});
    cases += each<clist>("an immutable list", TreeReaders, AllHolders, false, Count);
    cases += each<cvpc>("a sequence whose push_back gives a new one", TreeReaders, AllHolders, false, Count);
    cases += each<cvic>("a set whose insert gives a new one", TreeReaders, AllHolders, false, Count);
    EXPECT_GT(cases, 0u);
}

// A program's own sequence in place (a push_back of no result and a clear,
// the std::vector shape), of values and of pointers, by calls and by frames:
// core's in-place read_elements calls no test and gives the reader's more()
// the point after the program's clear and each add (DESIGN 1568). On
// 320d79259 json::parse, json::as and cbor::decode read a sequence of
// pointers by frames with a more() that counted alone (the clear's and the
// first add's holder gone: the program's push_back called 6 and 5 times on
// the destroyed container), and protobuf::decode's more() skipped the call
// after the clear (dead 1): 20 of 126 cases, the review's probe of round 0
TEST(ReadersChecked, ReadElementsInPlaceOfValues) {
    using namespace readers_checked;
    const std::vector<moment> after_clear = {moment::clear, moment::first_add, moment::last_add};
    static_assert(sgcl::detail::OpsTable<cvv<int64_t>>::value.in_place);
    size_t cases = 0;
    cases += each<cvv>("in place, values", TreeReaders, AllHolders, false, Count, after_clear);
    cases += each<cvv>("in place, values", TreeReaders, AllHolders, true, Count, after_clear);
    cases += each<cvv>("in place, messages", PbReaders, PbHolders, false, Count, after_clear);
    cases += each<cvv>("in place, messages", PbReaders, PbHolders, true, Count, after_clear);
    EXPECT_EQ(cases, 72u);
}

TEST(ReadersChecked, ReadElementsInPlaceOfPointers) {
    using namespace readers_checked;
    const std::vector<moment> after_clear = {moment::clear, moment::first_add, moment::last_add};
    const std::vector<reader> readers = {reader::parse, reader::as, reader::decode};
    static_assert(sgcl::detail::OpsTable<cvp<int64_t>>::value.in_place);
    static_assert(sgcl::detail::OpsTable<cvp<int64_t>>::value.element_of != nullptr);
    size_t cases = 0;
    cases += each<cvp>("in place, pointers", readers, AllHolders, false, Count, after_clear);
    cases += each<cvp>("in place, pointers", readers, AllHolders, true, Count, after_clear);
    EXPECT_EQ(cases, 54u);
}

// protobuf's readers of a program's own in-place sequence of numbers (its
// clear and push_back of no result: _flat_elements by calls and by frames,
// protobuf_json's flat reader) and protobuf::decode of a program's set of
// one-number records with an insert of no result and a clear (the shallow
// reader), each emptying the holder at its clear, its first and its last add.
// On 320d79259 protobuf::decode's _flat_elements called the destroyed
// container's push_back once after the clear, by calls and by frames (dead 1;
// the re-review's probe of round 1, request
// 01796046672725835000-core-open-read-45678); protobuf_json's and the shallow
// reader's read() tested before core's next add there
TEST(ReadersChecked, ReadElementsInPlaceOfNumbersProtobuf) {
    using namespace readers_checked;
    const std::vector<moment> after_clear = {moment::clear, moment::first_add, moment::last_add};
    size_t cases = 0;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (reader w : PbReaders) {
            for (moment m : after_clear) {
                const std::string name = std::string(reader_name(w)) + (frames ? " frames" : " calls") + " in place, numbers, optional2 at " + moment_name(m);
                cases += asked(name, run_holder<cvv<int64_t>>(w, holder::optional2, m, Count));
            }
        }
        for (moment m : after_clear) {
            const std::string name = std::string("protobuf::decode") + (frames ? " frames" : " calls") + " a set of one-number records, optional2 at " + moment_name(m);
            cases += asked(name, run_holder<cset<sel64>>(reader::pb_decode, holder::optional2, m, Count));
        }
    }
    EXPECT_EQ(cases, 18u);
}

// clone into a copy whose container is the program's own in place (numbers:
// clone's _read by index; records: _defaults, the copy's places gathered
// after), its holder an optional one or two levels up or a variant two
// levels up, emptied through the root the copy's tag setter gives at the
// container's clear, its first and its last add: the copy ends with
// std::logic_error, nothing asked of the destroyed container. On 320d79259
// clone called the destroyed container's push_back six times and returned a
// copy with no error (numbers at the clear), and the records' case ended
// the process by signal 11 (the re-review's probe of round 1)
TEST(ReadersChecked, CloneIntoTheProgramsInPlaceSequence) {
    using namespace readers_checked;
    const std::vector<moment> after_clear = {moment::clear, moment::first_add, moment::last_add};
    size_t cases = 0;
    for (moment m : after_clear) {
        const std::string at = std::string(" at ") + moment_name(m);
        cases += asked("clone optional1, numbers" + at, run_clone<r_opt1<cvv<int64_t>>, cvv<int64_t>>(m, Count));
        cases += asked("clone optional2, numbers" + at, run_clone<r_opt2<cvv<int64_t>>, cvv<int64_t>>(m, Count));
        cases += asked("clone variant2, numbers" + at, run_clone<r_var2<cvv<int64_t>>, cvv<int64_t>>(m, Count));
        cases += asked("clone optional1, records" + at, run_clone<r_opt1<cvv<pel>>, cvv<pel>>(m, Count));
        cases += asked("clone optional2, records" + at, run_clone<r_opt2<cvv<pel>>, cvv<pel>>(m, Count));
        cases += asked("clone variant2, records" + at, run_clone<r_var2<cvv<pel>>, cvv<pel>>(m, Count));
    }
    EXPECT_EQ(cases, 18u);
}

namespace readers_checked_deep {
    struct dnode;

    // a program's own sequence of pointers in place (a clear and a push_back
    // of no result), its elements read by its index through begin()
    struct dvec {
        using value_type = tracked_ptr<dnode>;
        sgcl::vector<tracked_ptr<dnode>> items;

        const tracked_ptr<dnode>* begin() const {
            return items.data();
        }
        const tracked_ptr<dnode>* end() const {
            return items.data() + items.size();
        }
        size_t size() const {
            return items.size();
        }
        void push_back(tracked_ptr<dnode>&& e) {
            items.push_back(std::move(e));
        }
        void clear() {
            items.clear();
        }
    };

    struct dnode {
        int64_t v = 0;
        dvec kids;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("k", kids);
        }
    };

    // levels nodes, each the only element of the one above
    dnode chain(int levels) {
        tracked_ptr<dnode> below;
        for (int i = levels - 1; i > 0; --i) {
            tracked_ptr<dnode> n = make_tracked<dnode>();
            n->v = i;
            if (below) {
                n->kids.items.push_back(below);
            }
            below = n;
        }
        dnode top;
        top.kids.items.push_back(below);
        return top;
    }

    // chain(levels) as JSON's text and as CBOR's bytes, made here: the
    // writers refuse a nesting deeper than 512 (a cycle?), so the input past
    // it is written by hand, its form held equal to the writers' below it
    std::string chain_text(int levels) {
        std::string t;
        for (int i = 0; i < levels - 1; ++i) {
            t += "{\"v\":" + std::to_string(i) + ",\"k\":[";
        }
        t += "{\"v\":" + std::to_string(levels - 1) + ",\"k\":[]}";
        for (int i = 0; i < levels - 1; ++i) {
            t += "]}";
        }
        return t;
    }

    void cbor_uint(std::vector<byte>& out, unsigned v) {
        if (v < 24) {
            out.push_back(byte(v));
        } else if (v < 256) {
            out.push_back(byte(0x18));
            out.push_back(byte(v));
        } else {
            out.push_back(byte(0x19));
            out.push_back(byte(v >> 8));
            out.push_back(byte(v & 0xff));
        }
    }

    std::vector<byte> chain_bytes(int levels) {
        std::vector<byte> b;
        for (int i = 0; i < levels; ++i) {
            b.push_back(byte(0xa2));   // a map of two: "v" and "k"
            b.push_back(byte(0x61));
            b.push_back(byte('v'));
            cbor_uint(b, unsigned(i));
            b.push_back(byte(0x61));
            b.push_back(byte('k'));
            b.push_back(byte(i + 1 < levels ? 0x81 : 0x80));   // an array of one, the innermost of none
        }
        return b;
    }

    // The levels of a value read, by a loop
    int levels_of(const dnode& top) {
        int n = 1;
        for (const dnode* d = &top; d->kids.size() == 1; d = d->kids.items[0].get()) {
            ++n;
        }
        return n;
    }
}

// A program's own vector of pointers nested 1500 levels deep (3000 of JSON's
// and CBOR's nesting) read by json::parse, json::as and cbor::decode on a
// thread of 128 KB of stack: below the first 32 levels the frames read it by
// its index, no stack a level (DESIGN 1568 round 2: it stays on the frames,
// its place found again after its clear and each add, which
// ReadElementsInPlaceOfPointers' frame cases ask), every level read back
TEST(ReadersChecked, AProgramsVectorOfPointersReadDeepOnASmallStack) {
    using namespace readers_checked_deep;
    constexpr int Levels = 1500;
    constexpr size_t Small = 128 * 1024;
    static_assert(sgcl::detail::OpsTable<dvec>::value.in_place);
    static_assert(sgcl::detail::OpsTable<dvec>::value.element_of != nullptr);
    {
        // the hand-made forms are the writers' where the writers reach
        const dnode top = chain(200);
        ASSERT_EQ(levels_of(top), 200);
        EXPECT_EQ(std::string(value_of(json::stringify(top)).as_string_view()), chain_text(200));
        const auto b = value_of(cbor::encode(top));
        EXPECT_EQ(std::vector<byte>(b.begin(), b.end()), chain_bytes(200));
    }
    const std::string text = chain_text(Levels);
    const std::vector<byte> bytes = chain_bytes(Levels);
    json::options jo;
    jo.max_depth = 2 * Levels + 8;
    cbor::options co;
    co.max_depth = 4 * Levels;   // 2 * Levels + 8 refused these levels: the decoder counts its nesting past two a level
    int parsed = 0, as_read = 0, decoded = 0;
    std::string why;
    small_stack::on_stack([&] {
        auto p = json::parse<dnode>(string_view(text), jo);
        if (p) {
            parsed = levels_of(*p);
        } else {
            why += std::string(p.error().message().as_string_view()) + "; ";
        }
        auto doc = json::parse(string_view(text), jo);
        if (doc) {
            auto a = doc->as<dnode>(jo);
            if (a) {
                as_read = levels_of(*a);
            } else {
                why += std::string(a.error().message().as_string_view()) + "; ";
            }
        }
        auto d = cbor::decode<dnode>(span<const byte>(bytes.data(), bytes.size()), co);
        if (d) {
            decoded = levels_of(*d);
        } else {
            why += std::string(d.error().message().as_string_view()) + "; ";
        }
    }, Small);
    EXPECT_EQ(parsed, Levels) << why;
    EXPECT_EQ(as_read, Levels) << why;
    EXPECT_EQ(decoded, Levels) << why;
}

// A map of the program's own, empty or not: core's take_entries builds it
// apart (its default constructor, its inserts) and assigns it after the last
// key; the key callback of the readers by frames throws where the map's
// holder is gone, before the first key too. On 361f9c5fc the empty map's
// default constructor was followed by core's assignment into the destroyed
// map (json::parse, json::as, cbor::decode: 3 of 12 each)
TEST(ReadersChecked, TakeEntriesOfTheProgramsMap) {
    using namespace readers_checked;
    size_t cases = 0;
    for (size_t n : {size_t(0), Count}) {
        cases += each<cmap>("a map", {reader::parse, reader::as, reader::decode}, AllHolders, true, n);
        cases += each<cmap>("a map", PbReaders, PbHolders, true, n);
    }
    EXPECT_EQ(cases, 42u);
}

// protobuf's decode of elements read as core adds them (a message of one
// number), the read failing at the last (a number past 32 bits): core's take
// of nothing empties the container again, and its default constructor (a
// container built apart) empties the holder. On 361f9c5fc core assigned over
// the destroyed container
TEST(ReadersChecked, ProtobufEmptiesTheProgramsContainerAfterAFailure) {
    using namespace readers_checked;
    size_t cases = 0;
    for (holder h : PbHolders) {
        const outcome v = run_holder<cvec<sel32>, cvec<sel64>>(reader::pb_decode, h, moment::last_ctor, Count);
        const outcome i = run_holder<cimm<sel32>, cimm<sel64>>(reader::pb_decode, h, moment::last_ctor, Count);
        report(std::string("protobuf::decode failing, a sequence with no clear, ") + holder_name(h), v);
        report(std::string("protobuf::decode failing, an immutable sequence, ") + holder_name(h), i);
        EXPECT_TRUE(gone(v)) << holder_name(h) << ": fired " << v.fired << " dead " << v.dead << " " << v.what;
        EXPECT_TRUE(gone(i)) << holder_name(h) << ": fired " << i.fired << " dead " << i.dead << " " << i.what;
        cases += 2;
    }
    EXPECT_EQ(cases, 2u);
}
