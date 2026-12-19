//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// box (DESIGN 600): a value that lives anywhere, with the semantics of the
// value. In place where the collector reads the memory (a stack, a managed
// object, a coroutine's frame); in a managed object of its own, owned as a
// unique_ptr owns, in unmanaged memory (a std container, new, a global, an
// exception object). A copy copies the value, the destructor destroys it
// at once.
#include <tests/types.h>

#include <exception>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        Node(const Node& o) : value(o.value) { ++alive; ++copies; }
        Node(Node&& o) noexcept : value(o.value) { o.value = 0; ++alive; ++moves; }
        Node& operator=(const Node& o) { value = o.value; ++copies; return *this; }
        Node& operator=(Node&& o) noexcept { value = o.value; o.value = 0; ++moves; return *this; }
        ~Node() {
            value = -1;
            --alive;
            if (detail::sweeping) {
                ++swept;
            }
        }
        int value;
        inline static sgcl::atomic<int> alive = {0};
        inline static sgcl::atomic<int> copies = {0};
        inline static sgcl::atomic<int> moves = {0};
        inline static sgcl::atomic<int> swept = {0};   // destroyed by a thread that sweeps
    };

    // A value with pointers inside, as an exception carries it
    struct Context {
        Context(string l, tracked_ptr<Node> n) : line(std::move(l)), node(std::move(n)) {}
        string line;
        tracked_ptr<Node> node;
    };

    struct parse_error : std::runtime_error {
        parse_error(const string& what, Context c)
        : std::runtime_error(what.c_str())
        , context(std::move(c)) {
        }
        box<Context> context;
    };

    // A box inside a managed object, and a std::vector of boxes inside one
    struct Holder {
        explicit Holder(int v) : value(std::in_place, v) {}
        box<Node> value;
    };

    struct VectorHolder {
        std::vector<box<Node>> values;
    };

    // Whether a box holds its value in place: the value is the box's room
    template<class T>
    bool in_place(const box<T>& b) {
        return static_cast<const void*>(b.get()) == static_cast<const void*>(&b);
    }

    // Throws with the frame that made the node gone, and collects while
    // the exception is in flight: the node lives only through the box in
    // the exception object
    SGCL_NOINLINE void throw_and_collect() {
        off_frame([] {
            throw parse_error("unexpected token", Context(string("let x ="), make_tracked<Node>(42)));
        });
    }

    // A box made in a managed coroutine frame: whether it was in place
    generator<int> boxed_in_a_frame(bool& placed) {
        box<Node> b(std::in_place, 3);
        placed = in_place(b);
        co_yield b->value;
    }

    // A box in static memory (made on first use: nothing of the library
    // runs before main)
    box<Node>& global_box() {
        static box<Node> b(std::in_place, 11);
        return b;
    }
}

// The place decided by the box's own address
TEST(Box_Tests, InPlaceWhereTracedUniqueElsewhere) {
    off_frame([] {
        box<Node> on_stack(std::in_place, 1);
        EXPECT_TRUE(in_place(on_stack));
        tracked_ptr holder = make_tracked<Holder>(2);
        EXPECT_TRUE(in_place(holder->value));                       // a member of a managed object
        bool framed = false;
        auto g = boxed_in_a_frame(framed);
        ASSERT_TRUE(g.next());
        EXPECT_TRUE(framed);                                        // a local of a managed frame
        EXPECT_EQ(g.value(), 3);
        std::vector<box<Node>> v;
        v.emplace_back(std::in_place, 4);
        EXPECT_FALSE(in_place(v[0]));                               // a std container
        auto* made = new box<Node>(std::in_place, 5);
        EXPECT_FALSE(in_place(*made));                              // new
        EXPECT_EQ((*made)->value, 5);
        delete made;
        EXPECT_FALSE(in_place(global_box()));                       // static memory
        EXPECT_EQ(global_box()->value, 11);
        EXPECT_TRUE(detail::Page::is_unique(v[0].get()));           // a managed object, owned
    });
}

// Made from arguments, from a value, by default, by deduction
TEST(Box_Tests, MadeInPlaceFromAValueOrByDefault) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([] {
        box<Context> a(std::in_place, string("a"), make_tracked<Node>(1));
        box<Context> b(Context(string("b"), make_tracked<Node>(2)));
        box c(string("c"));                                         // deduced: box<string>
        box<int> zero;                                              // value-initialized
        auto* unique_zero = new box<int>();
        EXPECT_EQ(a->node->value, 1);
        EXPECT_EQ((*b).node->value, 2);
        EXPECT_EQ(*c, "c");
        EXPECT_EQ(*zero, 0);
        EXPECT_EQ(**unique_zero, 0);
        delete unique_zero;
        EXPECT_EQ(a.get(), &*a);
        static_assert(!std::is_default_constructible_v<box<Node>>);   // no default for a T without one
        static_assert(std::is_same_v<decltype(*std::declval<const box<Node>&>()), const Node&>);
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A copy is a value of its own, in every pair of places
TEST(Box_Tests, ACopyIsDeep) {
    off_frame([] {
        box<Node> a(std::in_place, 5);
        std::vector<box<Node>> v;
        v.push_back(a);                                             // stack -> unmanaged
        box<Node> b = v[0];                                         // unmanaged -> stack
        v.push_back(v[0]);                                          // unmanaged -> unmanaged
        box<Node> c = a;                                            // stack -> stack
        a->value = 6;
        EXPECT_EQ(v[0]->value, 5);
        EXPECT_EQ(b->value, 5);
        EXPECT_EQ(c->value, 5);
        v[0]->value = 7;
        EXPECT_EQ(v[1]->value, 5);
        EXPECT_EQ(b->value, 5);
        EXPECT_NE(v[0].get(), v[1].get());
    });
}

// Moves: between two boxes in unmanaged memory the object handed over,
// the value not touched; every other move moves the value
TEST(Box_Tests, MovesWithinAndAcrossPlaces) {
    off_frame([] {
        std::vector<box<Node>> v;
        v.emplace_back(std::in_place, 1);
        Node* object = v[0].get();
        const int moves = Node::moves.load();
        auto* handed = new box<Node>(std::move(v[0]));              // unmanaged -> unmanaged
        EXPECT_EQ(handed->get(), object);
        EXPECT_EQ(v[0].get(), nullptr);                             // the source holds nothing
        EXPECT_EQ(Node::moves.load(), moves);
        box<Node> here(std::move(*handed));                         // unmanaged -> stack: the value moved
        EXPECT_TRUE(in_place(here));
        EXPECT_EQ(here->value, 1);
        EXPECT_EQ((*handed)->value, 0);                             // a moved-from value, still there
        EXPECT_EQ(Node::moves.load(), moves + 1);
        delete handed;
        v[0] = std::move(here);                                     // to the empty one: made again
        EXPECT_FALSE(in_place(v[0]));
        EXPECT_EQ(v[0]->value, 1);
        box<Node> there(std::move(v[0]));                           // and back
        EXPECT_TRUE(in_place(there));
        EXPECT_EQ(there->value, 1);
    });
}

// Assignment keeps each box's place and copies or moves the value
TEST(Box_Tests, AssignmentAcrossPlaces) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([] {
        box<Node> s(std::in_place, 1);
        std::vector<box<Node>> u;
        u.emplace_back(std::in_place, 2);
        u.emplace_back(std::in_place, 3);
        s = u[0];                                                   // unmanaged -> stack
        EXPECT_EQ(s->value, 2);
        EXPECT_TRUE(in_place(s));
        u[1] = s;                                                   // stack -> unmanaged
        EXPECT_EQ(u[1]->value, 2);
        s->value = 9;
        EXPECT_EQ(u[1]->value, 2);
        Node* kept = u[1].get();
        const int alive = Node::alive.load();
        u[1] = std::move(u[0]);                                     // unmanaged -> unmanaged: handed over
        EXPECT_EQ(u[0].get(), nullptr);
        EXPECT_NE(u[1].get(), kept);
        EXPECT_EQ(Node::alive.load(), alive - 1);                   // the old value destroyed at once
        u[0] = s;                                                   // a copy into the empty one
        EXPECT_EQ(u[0]->value, 9);
        s = std::move(u[1]);                                        // unmanaged -> stack: the value moved
        EXPECT_EQ(s->value, 2);
        EXPECT_EQ(u[1]->value, 0);
        s = s;
        s = std::move(s);
        EXPECT_EQ(s->value, 2);
        swap(u[0], u[1]);                                           // both unmanaged: the objects exchanged
        EXPECT_EQ(u[0]->value, 0);
        EXPECT_EQ(u[1]->value, 9);
        swap(s, u[1]);                                              // across: the values
        EXPECT_EQ(s->value, 9);
        EXPECT_EQ(u[1]->value, 2);
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// The destructor destroys the value at once, in either place, with no
// collection
TEST(Box_Tests, DestroyedAtOnce) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([&] {
        {
            box<Node> s(std::in_place, 1);
            EXPECT_EQ(Node::alive.load(), before + 1);
        }
        EXPECT_EQ(Node::alive.load(), before);
        auto* v = new std::vector<box<Node>>();
        v->emplace_back(std::in_place, 2);
        v->emplace_back(std::in_place, 3);
        EXPECT_EQ(Node::alive.load(), before + 2);
        v->pop_back();
        EXPECT_EQ(Node::alive.load(), before + 1);
        delete v;
        EXPECT_EQ(Node::alive.load(), before);
    });
}

// A std::vector of boxes inside a managed object that dies: the sweep runs
// the object's destructor, the vector's and the boxes', which destroy their
// objects there, on the thread that sweeps (an unregistered thread, which
// destroys a unique object as the owner's thread does: DESIGN 600)
TEST(Box_Tests, AUniqueValueDestroyedByTheSweep) {
    settle_heap();
    const int before = Node::alive.load();
    const int swept = Node::swept.load();
    off_frame([] {
        tracked_ptr holder = make_tracked<VectorHolder>();
        for (int i : range(3)) {
            holder->values.emplace_back(std::in_place, i);
        }
        EXPECT_FALSE(in_place(holder->values[0]));
    });
    EXPECT_EQ(Node::alive.load(), before + 3);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    EXPECT_EQ(Node::swept.load(), swept + 3);
}

// A unique value is a root: its tracked pointers keep their objects
// through collections, the frame that made them gone
TEST(Box_Tests, AUniqueValueKeepsWhatItHolds) {
    auto* v = new std::vector<box<Context>>();
    off_frame([&] {
        for (int i : range(3)) {
            v->emplace_back(std::in_place, string("line"), make_tracked<Node>(i));
        }
    });
    settle_heap();
    off_frame([&] {
        EXPECT_EQ((*v)[2]->node->value, 2);
        EXPECT_EQ((*v)[0]->line, "line");
    });
    const int alive = Node::alive.load();
    delete v;
    settle_heap();
    EXPECT_EQ(Node::alive.load(), alive - 3);
}

// An exception object with pointers inside, caught after a collection ran
// while it was in flight
TEST(Box_Tests, KeepsAnExceptionsPayloadInFlight) {
    settle_heap();
    const int before = Node::alive.load();
    int seen = 0;
    off_frame([&] {
        try {
            throw_and_collect();
        } catch (const parse_error& e) {
            settle_heap();                                          // the exception in flight, the frames that made it gone
            EXPECT_EQ(Node::alive.load(), before + 1);
            EXPECT_STREQ(e.what(), "unexpected token");
            EXPECT_EQ(e.context->line, "let x =");
            seen = e.context->node->value;
        }
    });
    EXPECT_EQ(seen, 42);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);                          // the exception destroyed, the payload with it
}

// The copies the runtime makes: exception_ptr, rethrow, catch by value (a
// copy of the payload: the same node, the context copied)
TEST(Box_Tests, SurvivesExceptionPtrAndRethrow) {
    settle_heap();
    const int before = Node::alive.load();
    std::exception_ptr kept;
    off_frame([&] {
        try {
            throw_and_collect();
        } catch (...) {
            kept = std::current_exception();
        }
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);                      // held by the exception in the exception_ptr
    int seen = 0;
    off_frame([&] {
        try {
            std::rethrow_exception(kept);
        } catch (parse_error e) {                                   // by value: a copy of the context of its own
            settle_heap();
            EXPECT_NE(e.context.get(), nullptr);
            e.context->line = string("changed");
            seen = e.context->node->value;
        }
    });
    EXPECT_EQ(seen, 42);
    off_frame([&] {
        try {
            std::rethrow_exception(kept);
        } catch (const parse_error& e) {
            EXPECT_EQ(e.context->line, "let x =");                  // the copy's change is the copy's
        }
    });
    kept = nullptr;
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A T whose copy throws (the exception policy: element operations propagate,
// basic guarantee): a copy construction that throws leaves no value and no
// slot behind, in place or in a managed object of its own; an assignment
// that throws leaves both boxes valid (DESIGN 408, review box-2026-10-17)
namespace {
    struct Fragile {
        explicit Fragile(int v) : value(v) { ++alive; }
        Fragile(const Fragile& o) : value(o.value) {
            if (fail) {
                throw std::runtime_error("copy");
            }
            ++alive;
        }
        Fragile& operator=(const Fragile& o) {
            if (fail) {
                throw std::runtime_error("assign");
            }
            value = o.value;
            return *this;
        }
        ~Fragile() { --alive; }
        string text = string("fragile");
        int value;
        inline static sgcl::atomic<int> alive = {0};
        inline static bool fail = false;
    };

    // Over-aligned: the value aligned in either place
    struct alignas(64) Wide {
        explicit Wide(int v) : value(v) {}
        tracked_ptr<Node> node;
        int value;
    };

    struct WideHolder {
        explicit WideHolder(int v) : wide(std::in_place, v) {}
        box<Wide> wide;
    };
}

TEST(Box_Tests, ACopyThatThrowsLeavesNothingBehind) {
    settle_heap();
    const int before = Fragile::alive.load();
    const size_t slots = live_objects_named("7Fragile");
    off_frame([&] {
        box<Fragile> source(std::in_place, 7);
        std::vector<box<Fragile>> v;
        v.emplace_back(std::in_place, 8);
        Fragile::fail = true;
        EXPECT_THROW(box<Fragile> in_place_copy(source), std::runtime_error);   // in place
        EXPECT_THROW((void)new box<Fragile>(source), std::runtime_error);       // a managed object of its own
        EXPECT_THROW(source = v[0], std::runtime_error);                        // assignments: both stay valid
        EXPECT_THROW(v[0] = source, std::runtime_error);
        Fragile::fail = false;
        EXPECT_EQ(source->value, 7);
        EXPECT_EQ(v[0]->value, 8);
        EXPECT_EQ(source->text, "fragile");
        EXPECT_EQ(Fragile::alive.load(), before + 2);
        source = v[0];
        EXPECT_EQ(source->value, 8);
    });
    settle_heap();
    EXPECT_EQ(Fragile::alive.load(), before);
    EXPECT_EQ(live_objects_named("7Fragile"), slots);                           // the failed construction's slot freed
}

TEST(Box_Tests, AnOverAlignedValueInEitherPlace) {
    off_frame([] {
        box<Wide> on_stack(std::in_place, 1);
        EXPECT_TRUE(in_place(on_stack));
        std::vector<box<Wide>> v;
        for (int i : range(8)) {
            v.emplace_back(std::in_place, i);
        }
        tracked_ptr holder = make_tracked<WideHolder>(9);
        EXPECT_EQ((uintptr_t)on_stack.get() % 64, 0u);
        EXPECT_EQ((uintptr_t)holder->wide.get() % 64, 0u);
        EXPECT_TRUE(in_place(holder->wide));
        for (int i : range(8)) {
            EXPECT_FALSE(in_place(v[i]));
            EXPECT_EQ((uintptr_t)v[i].get() % 64, 0u);
            EXPECT_EQ(v[i]->value, i);
        }
        box<Wide> copy = v[3];
        EXPECT_EQ((uintptr_t)copy.get() % 64, 0u);
        EXPECT_EQ(copy->value, 3);
    });
}

// box<T> holds exactly T (owner 2026-10-17, DESIGN 600): a derived type is
// refused at compile time (tests/compile_fail/box_slicing.cpp, run by
// ctest); T itself is taken from every source. In Debug a derived object
// passed by a reference to T is caught where its type is known: T's own
// dynamic type, or the managed object the reference starts
namespace {
    struct Shape {
        virtual ~Shape() = default;
        int side = 1;
    };

    struct Square : Shape {
        int extra = 2;
    };

    struct Plain {
        int a = 3;
    };

    struct PlainDerived : Plain {
        int b = 4;
    };

    struct HoldsPlain {   // a Plain member at offset 0 and one at an offset
        Plain first;
        Plain second;
    };

    void take(const Shape& s) {
        box<Shape> b(s);
        (void)b;
    }

    void take_plain(const Plain& p) {
        box<Plain> b(p);
        (void)b;
    }
}

static_assert(std::is_constructible_v<box<Plain>, const Plain&> && std::is_constructible_v<box<Plain>, Plain&&>);

// The refusal is a constraint, so the traits are honest (owner 2026-10-17):
// false for a derived type, a box of one and in_place with one, true for T
static_assert(!std::is_constructible_v<box<Plain>, PlainDerived>);
static_assert(!std::is_constructible_v<box<Plain>, const PlainDerived&>);
static_assert(!std::is_constructible_v<box<Plain>, std::in_place_t, PlainDerived>);
static_assert(!std::is_constructible_v<box<Plain>, box<PlainDerived>>);
static_assert(!std::is_constructible_v<box<Plain>, const box<PlainDerived>&>);
static_assert(!std::is_convertible_v<PlainDerived, box<Plain>>);
static_assert(!std::is_assignable_v<box<Plain>&, PlainDerived>);
static_assert(!std::is_assignable_v<box<Plain>&, const box<PlainDerived>&>);
static_assert(!std::is_constructible_v<box<Shape>, Square>);
static_assert(std::is_constructible_v<box<Plain>, Plain> && std::is_constructible_v<box<Plain>, std::in_place_t, const Plain&>);
static_assert(std::is_assignable_v<box<Plain>&, Plain> && std::is_assignable_v<box<Plain>&, const box<Plain>&>);
static_assert(std::is_copy_constructible_v<box<Plain>> && std::is_move_constructible_v<box<Plain>>);

// Recursive and incomplete types: a box of a type in the containers of that
// type, and a box of a type only declared, named before it is complete
namespace {
    struct Tree {
        int value = 0;
        std::vector<box<Tree>> kids;
        sgcl::vector<box<Tree>> managed_kids;
    };

    struct Later;
    box<Later>* forward_box = nullptr;   // the type named while Later is incomplete
    void takes(const box<Later>&);

    struct Later {
        int value = 5;
    };

    void takes(const box<Later>& b) {
        EXPECT_EQ(b->value, 5);
    }
}

static_assert(std::is_copy_constructible_v<Tree> && std::is_constructible_v<box<Tree>, const Tree&>);

TEST(Box_Tests, RecursiveAndIncompleteTypes) {
    Tree root;
    root.kids.emplace_back(std::in_place);
    root.kids[0]->kids.emplace_back(std::in_place);
    root.kids[0]->kids[0]->value = 7;
    root.managed_kids.emplace_back(Tree{3, {}, {}});
    box<Tree> copy = root;   // deep: the boxes copy their trees
    copy->kids[0]->kids[0]->value = 8;
    EXPECT_EQ(root.kids[0]->kids[0]->value, 7);
    EXPECT_EQ(copy->managed_kids[0]->value, 3);
    box<Later> later;
    forward_box = &later;
    takes(*forward_box);
    forward_box = nullptr;
}

TEST(Box_Tests, ExactlyTIsTaken) {
    Plain p;
    box<Plain> a = p;
    box<Plain> b(std::in_place, p);
    box<Plain> c = Plain{};
    a = b;
    EXPECT_EQ(a->a, 3);
    EXPECT_EQ(c->a, 3);
    tracked_ptr holder = make_tracked<HoldsPlain>();
    take_plain(holder->first);    // a member at offset 0 of an object not derived from Plain: no slicing
    take_plain(holder->second);   // a member at an offset
    Shape shape;
    take(shape);                  // a polymorphic T of its own type
    tracked_ptr managed = make_tracked<Plain>();
    take_plain(*managed);         // a managed Plain
}

#if !defined(NDEBUG)
TEST(Box_Tests, ASlicedDerivedObjectAssertsInDebug) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        Square square;
        take(square);             // its dynamic type
    }, "box<T> would slice a derived object");
    EXPECT_DEATH({
        tracked_ptr derived = make_tracked<PlainDerived>();
        take_plain(*derived);     // the managed object it starts is a PlainDerived
    }, "box<T> would slice a derived object");
}
#endif
