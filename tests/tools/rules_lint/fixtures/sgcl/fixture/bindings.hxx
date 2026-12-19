// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of the fixture tree: a tracked_ptr to an
// object still in its unique_ptr (RULES 3.3, pitfall 30, DESIGN 767), code U1, point 1 — in a constructor, a
// tracked_ptr or weak_ptr made from `this`, from the address of a member, or from what a pointer-like member holds,
// alone or as the argument of another constructor (an interface value, a function's capture), a root_ptr set to this
// too (RULES 3.4's root needs the object shared), a call of a method of this whose walk reaches a binding (package
// 1467: per called method). A copy of a tracked_ptr member is none, a binding in an ordinary method is none for point
// 1 (it makes the calls through a unique_ptr that reach it ones point 2 lists, src/bindings.cxx). The classes are named as detail types, so that the codes of the public
// API stay out of the way. Each line with an "expect:" comment says what the lint must find; a line without, nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/function.h>
#include <sgcl/io/stream.h>

namespace sgcl::fixture {
    struct Part {
        int n = 0;
    };

    // a stream an io::reader binds
    struct Source {
        using families = sgcl::families<io::family::reader>;   // an io::reader binds a declared member alone
        int calls = 0;
        expected<size_t, io::error> read(span<byte>) {
            ++calls;
            return size_t(0);
        }
    };

    struct Bound {   // expect: P2: a raw pointer to a managed record beside tracked words, no zeroing destructor
        Part _part;
        optional<Source> _source;
        Part* _raw = nullptr;                                     // expect: P1
        tracked_ptr<Part> _keep;
        tracked_ptr<Part> _other;
        tracked_ptr<Bound> _self;
        io::reader _in;
        function<int()> _job;

        explicit Bound(const tracked_ptr<Part>& other)
        : _keep(tracked_ptr<Part>(&_part))                        // expect: U1: the address of a member
        , _other(other) {                                         // expect: none: a copy of a tracked_ptr
            _self = tracked_ptr<Bound>(this);                     // expect: U1: this
            tracked_ptr<Source> s(&*_source);                     // expect: U1: what an optional member holds
            _in = io::reader(tracked_ptr<Source>(&*_source));     // expect: U1: inside an interface value
            _keep = tracked_ptr<Part>(&*_raw);                    // expect: U1: what a raw pointer member holds
            _job = function<int()>([keep = tracked_ptr<Bound>(this)] { return keep->_part.n; });   // expect: U1: a capture made here
            _job = function<int()>([this] { return tracked_ptr<Part>(&_part)->n; });   // expect: T1: the body runs later, no U1
            _keep = _other;                                       // expect: none: a copy
        }

        void attach() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
    };

    // a root_ptr set to this in a constructor: the object is still unique (RULES 3.4's form needs it shared)
    struct Rooted {
        root_ptr<Rooted> _self;                                   // expect: R1

        Rooted() {
            _self = tracked_ptr<Rooted>(this);                    // expect: U1: a root_ptr set to this, still unique
        }

        void stop() {
            _self = nullptr;
        }
    };

    // a constructor that calls a method of this: listed when the method's walk reaches a binding, as point 2 decides
    struct CallsBinder {
        Part _part;
        tracked_ptr<Part> _p;

        CallsBinder() {
            bind();                                               // expect: U1: a method of this that binds
        }

        void bind() {
            _p = tracked_ptr<Part>(&_part);                       // expect: none: a method, not a constructor
        }
    };

    struct CallsPlain {
        Part _part;

        CallsPlain() {
            count();                                              // expect: none: count binds nothing
        }

        void count() {
            ++_part.n;
        }
    };

    // a class that is itself a tracked_ptr: a copy of `*this` in its method takes no address, its class binds nothing
    struct Pointer : tracked_ptr<Part> {
        Pointer() {
            init();                                               // expect: none: a copy of *this binds nothing
        }

        void init() {
        }

        tracked_ptr<Part> twin() const {
            tracked_ptr<Part> t = *this;                          // expect: none: a copy of a tracked_ptr
            return t;
        }
    };

    // the default initializer of a field runs in every constructor, the implicit one too
    struct Defaulted {
        Part _part;
        tracked_ptr<Part> _p{&_part};                             // expect: U1: a default member initializer
    };

    // a member of a class template, read in its instantiation (src/bindings.cxx makes one)
    template<class T>
    struct Holder {
        T _value;
        tracked_ptr<T> _p;

        Holder()
        : _p(&_value) {                                           // expect: U1: in the instantiation
        }
    };

    // point 2's classes: one that binds a member in a method, one that binds nothing, one that keeps itself
    // through its own unique_ptr (RULES 3.4), one whose binding method is defined after the call
    struct Setup {
        Part _part;
        tracked_ptr<Part> _keep;

        void setup() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
    };

    struct Plain {
        Part _part;

        void setup() {
            ++_part.n;
        }
    };

    struct Keeper {
        unique_ptr<Keeper> _self;                                 // expect: R1
        Part _part;
        tracked_ptr<Part> _keep;

        void setup() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
    };

    struct Late {
        Part _part;
        tracked_ptr<Part> _keep;

        void setup();
    };

    // a method that sets a root_ptr to this: RULES 3.4's form once the object is shared, U1 through the unique_ptr
    struct RootStart {
        root_ptr<RootStart> _self;                                // expect: R1

        void start() {
            _self = tracked_ptr<RootStart>(this);                 // expect: none: a method, not a constructor
        }
    };

    // a member whose own method binds its this, inside a class that binds nothing itself
    struct Attachable {
        tracked_ptr<Attachable> _keep;

        void attach() {
            _keep = tracked_ptr<Attachable>(this);                // expect: none: a method, not a constructor
        }
    };

    struct Outer {
        Attachable _sub;
    };

    // package 1467: point 2 per called method. One method binds and another does not; a method reaches a binding
    // through a method of this, through a member's own method, through a function given *this or given a part; a
    // method whose body no unit holds is undecided (src/bindings.cxx calls each)
    void bind_part(Part& p, tracked_ptr<Part>& out);

    struct Mixed {
        Part _part;
        Attachable _sub;
        tracked_ptr<Part> _keep;

        void bind() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
        void read() {
            ++_part.n;
        }
        void through() {
            read();
            bind();
        }
        void through_member() {
            _sub.attach();
        }
        void through_part() {
            bind_part(_part, _keep);
        }
        void hand_on();
        void elsewhere();   // defined in no unit of the fixtures: its body lies in another unit
    };

    // package 1481: U1's join across units. Methods whose bodies src/bindings_defs.cxx and src/bindings_more.cxx
    // hold: one that binds nothing there (the row leaves), one that binds there (decided), one whose walk there
    // reaches a body no unit holds (undecided, naming it), two of two units that call each other (a cycle,
    // undecided), a function given the object that binds it there; and the forms of the review of 1467's O1
    // (src/bindings.cxx calls each): an explicit cast of this, a local reference or pointer made from the object, a
    // lambda called where it is written, the object handed on through a cast
    struct CastBase {
        Part _base_part;
        tracked_ptr<Part> _base_keep;
        void bind_base() {
            _base_keep = tracked_ptr<Part>(&_base_part);          // expect: none: a method, not a constructor
        }
    };
    struct Joined : CastBase {
        Part _part;
        tracked_ptr<Part> _keep;
        void bind() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
        void plain() {
            ++_part.n;
        }
        void join_none();         // src/bindings_defs.cxx: binds nothing
        void join_bind();         // src/bindings_defs.cxx: binds through a method of this
        void join_unseen();       // src/bindings_defs.cxx: calls elsewhere(), whose body no unit holds
        void join_cycle();        // src/bindings_defs.cxx: calls join_cycle_back() of src/bindings_more.cxx
        void join_cycle_back();   // src/bindings_more.cxx: calls join_cycle() back
        void elsewhere();         // no unit of the fixtures holds its body
        void cast_this() {
            static_cast<CastBase*>(this)->bind_base();
        }
        void alias_this() {
            auto& self = *this;
            self.bind();
        }
        void pointer_alias() {
            Joined* q = this;
            q->bind();
        }
        void lambda_now() {
            [this] { bind(); }();
        }
        void lambda_later() {
            auto f = [this] { bind(); };
            (void)f;
        }
        void hand_cast();   // src/bindings.cxx: gives static_cast<CastBase&>(*this) to keep_base
    };
    void join_fn(Joined& j);   // src/bindings_defs.cxx: binds a part of its parameter
    // package 1506: the object handed on as untyped memory, as box's constructor hands this to
    // detail::traced_place_slow(const void*); the unit that holds the body prints its walk for the parameter too
    void place_untyped(const void* p);       // src/bindings_defs.cxx: reads the address alone
    void place_untyped_far(const void* p);   // src/bindings_defs.cxx: hands it to elsewhere_untyped
    void elsewhere_untyped(const void* p);   // no unit of the fixtures holds its body

    // point 1 per called method (xz's shape): a constructor's call of a method of this that binds nothing, in a
    // class whose other method binds, is none; one that reaches a binding through a method of this is listed
    struct StartsPlain {
        Part _part;
        tracked_ptr<Part> _keep;

        StartsPlain() {
            start();                                              // expect: none: start binds nothing (package 1467)
        }

        void start() {
            ++_part.n;
        }
        void write() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
    };

    struct StartsBinder {
        Part _part;
        tracked_ptr<Part> _keep;

        StartsBinder() {
            start();                                              // expect: U1: start calls bind, which binds
        }

        void start() {
            bind();
        }
        void bind() {
            _keep = tracked_ptr<Part>(&_part);                    // expect: none: a method, not a constructor
        }
    };

    // fix round 1 of package 1481 (D3): a base's method whose body src/bindings_defs.cxx holds calls a virtual, which
    // the object's class overrides with a binding (the join cannot see the object's class: unseen), and one whose
    // virtual is final there (resolved: none)
    struct VirtualBase {
        virtual ~VirtualBase() = default;
        void run();   // src/bindings_defs.cxx: calls hook()
        void run_final();   // src/bindings_defs.cxx: calls sealed()
        virtual void hook() {
        }
        virtual void sealed() final {
        }
    };
    struct VirtualDerived : VirtualBase {
        Part _vpart;
        tracked_ptr<Part> _vkeep;
        void hook() override {
            _vkeep = tracked_ptr<Part>(&_vpart);                  // expect: none: a method, not a constructor
        }
    };
}
