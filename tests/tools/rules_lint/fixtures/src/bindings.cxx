// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): U1's point 2 (RULES 3.3, pitfall 30, DESIGN 767) —
// a variable that make_tracked<T> initialized, still a unique_ptr, through which a method of T is called or whose
// object is handed on by reference or pointer, where the walk of the method called, or of the function the object is
// handed to, reaches a binding (package 1467: per called method; the header, sgcl/fixture/bindings.hxx, whose lines
// say what point 1 finds there), a method that sets a root_ptr to this among them, and through another local
// unique_ptr the object was moved into; undecided where the walk reaches a body no unit holds. None for a method or a
// function that reaches no binding, for a T that binds nothing, for
// the move into a field of the object itself (RULES 3.4), after the release into a tracked_ptr, for a call through
// a tracked_ptr, and for the form the tool does not follow (docs/tools/rules_lint.md, "What it does not cover"): a
// method of a member; a local reference to the object and a lambda called at once are followed (package 1481), and
// so is a body another unit holds, by the driver's join (src/bindings_defs.cxx, src/bindings_more.cxx). Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/bindings.hxx"

using namespace sgcl;
using namespace sgcl::fixture;

void use(Setup& s) {
    ++s._part.n;
}

void use_pointer(Setup* s) {
    ++s->_part.n;
}

void use_binding(Setup& s) {
    s.setup();
}

void keep_through(Mixed& m) {
    m.bind();
}

void look_at(const Mixed& m) {
    (void)m._part.n;
}

void elsewhere_fn(Mixed& m);   // defined in no unit of the fixtures

void sgcl::fixture::bind_part(Part& p, tracked_ptr<Part>& out) {
    out = tracked_ptr<Part>(&p);
}

void Mixed::hand_on() {
    keep_through(*this);
}

void use_copy(Setup s) {
    ++s._part.n;
}

tracked_ptr<Setup> bindings() {
    Holder<Part> holder;
    auto r = make_tracked<Setup>();
    r->setup();                                                   // expect: U1: Setup::setup binds a member
    (*r).setup();                                                 // expect: U1
    use(*r);                                                      // expect: none: by reference, use binds nothing
    use_pointer(r.get());                                         // expect: none: by pointer, binds nothing
    use_binding(*r);                                              // expect: U1: by reference, use_binding binds
    use_copy(*r);                                                 // expect: none: a copy
    make_tracked<Setup>()->setup();                               // expect: U1: the temporary
    auto p = make_tracked<Plain>();
    p->setup();                                                   // expect: none: Plain binds nothing
    auto k = make_tracked<Keeper>();
    k->_self = std::move(k);                                      // expect: none: moved into a field of its own
    auto s = make_tracked<Setup>();
    tracked_ptr<Setup> t(std::move(s));                           // expect: none: released into a tracked_ptr
    t->setup();                                                   // expect: none: a call through a tracked_ptr
    auto l = make_tracked<Late>();
    l->setup();                                                   // expect: U1: the binding is defined below
    tracked_ptr<Late> late(std::move(l));
    auto rs = make_tracked<RootStart>();
    rs->start();                                                  // expect: U1: a root_ptr set to this, still unique
    tracked_ptr<RootStart> started(std::move(rs));
    started->start();                                             // expect: none: shared now, RULES 3.4's form
    auto m1 = make_tracked<Setup>();
    auto m2 = std::move(m1);                                      // expect: none: a move into another unique_ptr
    m2->setup();                                                  // expect: U1: the watch moved with the object
    tracked_ptr<Setup> moved(std::move(m2));
    auto c1 = make_tracked<Setup>();
    auto& object = *c1;
    object.setup();                                               // expect: U1: a local reference to the object (package 1481)
    auto c2 = make_tracked<Setup>();
    [&] { c2->setup(); }();                                       // expect: U1: a lambda called where it is written (package 1481)
    auto c3 = make_tracked<Outer>();
    c3->_sub.attach();                                            // expect: none: not covered, the page says so (a method of a member)
    tracked_ptr<Setup> t1(std::move(c1)), t2(std::move(c2));
    tracked_ptr<Outer> t3(std::move(c3));
    auto x = make_tracked<Mixed>();
    x->read();                                                    // expect: none: read reaches no binding (package 1467)
    x->bind();                                                    // expect: U1: the method called binds
    x->through();                                                 // expect: U1: through a method of this
    x->through_member();                                          // expect: U1: a member's own method binds the member
    x->through_part();                                            // expect: U1: a part handed to a function that binds it
    x->hand_on();                                                 // expect: U1: through a function given *this
    keep_through(*x);                                             // expect: U1: by reference to a function that binds
    look_at(*x);                                                  // expect: none: by reference to one that binds nothing
    tracked_ptr<Mixed> xs(std::move(x));
    StartsPlain plain;
    StartsBinder binder;
    (void)plain;
    (void)binder;
    return tracked_ptr<Setup>(std::move(r));
}

// the undecided calls (package 1467): a method of the object, and a function given the object, whose bodies no unit
// of the fixtures holds
void bindings_elsewhere() {
    auto x = make_tracked<Mixed>();
    x->elsewhere();                                               // expect: U1: undecided, its body lies in another unit
    elsewhere_fn(*x);                                             // expect: U1: undecided, the function lies in another unit
    tracked_ptr<Mixed> xs(std::move(x));
}

void Late::setup() {
    _keep = tracked_ptr<Part>(&_part);                            // expect: none: a method, not a constructor
}

// package 1481: the join across units (the bodies in src/bindings_defs.cxx and src/bindings_more.cxx)
void bindings_joined_bind() {
    auto x = make_tracked<Joined>();
    x->join_bind();                                               // expect: U1: decided by the unit that holds the body
    join_fn(*x);                                                  // expect: U1: decided by the unit that holds join_fn
    tracked_ptr<Joined> xs(std::move(x));
}

void bindings_joined_none() {
    auto x = make_tracked<Joined>();
    x->join_none();                                               // expect: none: the body's unit reaches no binding
    tracked_ptr<Joined> xs(std::move(x));
}

// fix round 1 of package 1481 (D3): a virtual the joined body calls on the object
void bindings_joined_virtual() {
    auto x = make_tracked<VirtualDerived>();
    x->run();                                                     // expect: U1: run calls hook(), which the class may override
    x->run_final();                                               // expect: none: the virtual it calls is final
    tracked_ptr<VirtualDerived> xs(std::move(x));
}

void bindings_joined_unseen() {
    auto x = make_tracked<Joined>();
    x->join_unseen();                                             // expect: U1: undecided, its walk reaches elsewhere
    x->join_cycle();                                              // expect: U1: undecided, a cycle across two units
    tracked_ptr<Joined> xs(std::move(x));
}

// package 1506: a constructor's method handing this on as untyped memory to a body of another unit (box's
// constructor and detail::traced_place_slow): the join reads the walk of that unit for a void pointer too
namespace sgcl::fixture {
    struct UntypedPlaced {
        int n = 0;
        UntypedPlaced() {
            place();                                              // expect: none: place_untyped's unit reaches no binding
        }
        void place() {
            place_untyped(this);
        }
    };
    struct UntypedFar {
        int n = 0;
        UntypedFar() {
            place();                                              // expect: U1: undecided, its walk reaches elsewhere_untyped
        }
        void place() {
            place_untyped_far(this);
        }
    };
}

// package 1481, the review of 1467's O1: what the walk follows now
void keep_base(CastBase& b) {
    b.bind_base();
}

void Joined::hand_cast() {
    keep_base(static_cast<CastBase&>(*this));
}

void bindings_o1() {
    auto x = make_tracked<Joined>();
    x->cast_this();                                               // expect: U1: an explicit cast of this
    x->alias_this();                                              // expect: U1: a local reference to the object
    x->pointer_alias();                                           // expect: U1: a local pointer to the object
    x->lambda_now();                                              // expect: U1: a lambda called where it is written
    x->lambda_later();                                            // expect: none: a lambda's body runs later
    x->hand_cast();                                               // expect: U1: the object handed on through a cast
    tracked_ptr<Joined> xs(std::move(x));
}
