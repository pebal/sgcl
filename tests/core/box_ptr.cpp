//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// box_ptr (DESIGN 600): a shared pointer that lives anywhere, a traced word
// where the collector reads it (a stack, a managed object, a coroutine's
// frame) and a root's cell elsewhere. A cycle through a box_ptr in managed
// memory or a frame is an ordinary one, collected; a root_ptr there kept it
// (the tests below fail with root_ptr in place of box_ptr: DESIGN 600).
#include <tests/types.h>

#include <functional>
#include <optional>
#include <vector>

namespace {
    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    // A ring of objects linked by box_ptrs: managed memory, traced
    struct Ring {
        explicit Ring(int v) : node(v) {}
        Node node;
        box_ptr<Ring> next;
    };

    // An object that holds a generator, whose frame holds the object back
    // through a box_ptr parameter (copied into the frame)
    struct Back {
        explicit Back(int v) : node(v) {}
        Node node;
        generator<int> g;
    };

    generator<int> holds_back(box_ptr<Back> back) {
        co_yield back->node.value;
        co_yield 0;
    }

    // Whether a box_ptr holds its object by its own word (traced) or a cell
    template<class T>
    bool traced(const box_ptr<T>& p) {
        return static_cast<const void*>(&p.ptr()) == static_cast<const void*>(&p);
    }
}

static_assert(sizeof(box_ptr<Node>) == sizeof(void*), "one word in either form");

// The form decided by the pointer's address
TEST(BoxPtr_Tests, TracedWhereTracedACellElsewhere) {
    off_frame([] {
        box_ptr<Node> on_stack = make_tracked<Node>(1);
        EXPECT_TRUE(traced(on_stack));
        tracked_ptr ring = make_tracked<Ring>(2);
        EXPECT_TRUE(traced(ring->next));                            // a member of a managed object
        std::vector<box_ptr<Node>> v;
        v.emplace_back(on_stack);
        EXPECT_FALSE(traced(v[0]));                                 // a std container: a cell
        auto* made = new box_ptr<Node>(on_stack);
        EXPECT_FALSE(traced(*made));
        EXPECT_EQ(made->get(), on_stack.get());
        delete made;
        box_ptr<Node> back = std::move(v[0]);                       // a move decides again
        EXPECT_TRUE(traced(back));
        EXPECT_EQ(back.get(), on_stack.get());
        EXPECT_FALSE(v[0]);
    });
}

// Copies share, a move leaves the source null, assignments of every kind
TEST(BoxPtr_Tests, CopiesShareMovesEmpty) {
    off_frame([] {
        box_ptr<Node> a = make_tracked<Node>(5);
        std::vector<box_ptr<Node>> v(2);
        EXPECT_FALSE(v[0]);
        v[0] = a;
        EXPECT_EQ(v[0].get(), a.get());
        v[0]->value = 6;
        EXPECT_EQ(a->value, 6);
        v[1] = std::move(v[0]);
        EXPECT_FALSE(v[0]);
        EXPECT_TRUE(v[1] == a);
        tracked_ptr<Node> t = v[1];                                 // the tracked_ptr it holds by
        EXPECT_EQ(t.get(), a.get());
        const tracked_ptr<Node>& word = a;
        EXPECT_EQ(&word, &a.ptr());
        v[0] = make_tracked<Node>(7);                               // from a unique_ptr
        EXPECT_EQ(v[0]->value, 7);
        v[0] = nullptr;
        EXPECT_TRUE(v[0] == nullptr);
        v[0].reset(t);
        EXPECT_TRUE(v[0] == t);
        swap(v[0], v[1]);
        EXPECT_TRUE(v[0] == v[1]);
        box_ptr<const Node> c = a;                                  // a converting copy
        EXPECT_EQ(c.get(), a.get());
        EXPECT_TRUE(a.is<Node>());
        EXPECT_TRUE(a.type() == typeid(Node));
        EXPECT_EQ(std::hash<box_ptr<Node>>{}(a), std::hash<const void*>{}(a.get()));
        a = a;
        a = std::move(a);
        EXPECT_EQ(a->value, 6);
        a.reset();
        a.reset();
        EXPECT_FALSE(a);
        box_ptr<Node> n(nullptr);
        EXPECT_FALSE(n);
        EXPECT_EQ(n.get(), nullptr);
        EXPECT_FALSE(n.is<Node>());
    });
}

// In unmanaged memory a root: the object kept through collections with
// the frame that made it gone, let go of with the pointer
TEST(BoxPtr_Tests, AnUnmanagedOneKeepsItsObject) {
    settle_heap();
    const int before = Node::alive.load();
    auto* v = new std::vector<box_ptr<Node>>();
    off_frame([&] {
        for (int i : range(3)) {
            v->emplace_back(make_tracked<Node>(i));
        }
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 3);
    off_frame([&] {
        EXPECT_EQ((*v)[2]->value, 2);
    });
    delete v;
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A cycle through box_ptrs inside managed objects is collected (with
// root_ptr in their place the two kept each other for ever)
TEST(BoxPtr_Tests, ACycleInManagedObjectsIsCollected) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([] {
        tracked_ptr a = make_tracked<Ring>(1);
        tracked_ptr b = make_tracked<Ring>(2);
        a->next = b;
        b->next = a;
        tracked_ptr c = make_tracked<Ring>(3);
        c->next = c;                                                // a cycle of one
    });
    EXPECT_EQ(Node::alive.load(), before + 3);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A cycle through a box_ptr in a coroutine's frame: the object holds the
// generator, the frame holds the object. Collected, the frame destroyed by
// the sweep (with a root_ptr parameter in its place both stayed)
TEST(BoxPtr_Tests, ACycleThroughAFrameIsCollected) {
    settle_heap();
    const int before = Node::alive.load();
    off_frame([] {
        tracked_ptr back = make_tracked<Back>(4);
        back->g = holds_back(back);
        ASSERT_TRUE(back->g.next());
        EXPECT_EQ(back->g.value(), 4);
    });
    EXPECT_EQ(Node::alive.load(), before + 1);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// An odd address in either form (the owner's finding, DESIGN 600): a
// tracked_ptr may address a part of an object, a char member at an odd
// offset among them, so a traced box_ptr<char> holds an address whose low
// bit is set. The first version tagged the cell form with that bit: the
// traced word was read as a cell at the address below it, and a store
// wrote a pointer over the object's bytes. The tag is bit 63 now. Each form
// reads and writes the byte, keeps the object through collections, and
// leaves the bytes around it as they were
namespace {
    struct Bytes {
        Bytes() {
            for (int i : range(24)) {
                data[i] = char('a' + i);
            }
            ++alive;
        }
        ~Bytes() { --alive; }
        char data[24];
        inline static sgcl::atomic<int> alive = {0};
    };

    struct ByteHolder {
        box_ptr<char> p;
    };

    // The bytes but the one at 1, as made
    bool around_intact(const Bytes& b) {
        for (int i : range(24)) {
            if (i != 1 && b.data[i] != char('a' + i)) {
                return false;
            }
        }
        return true;
    }
}

TEST(BoxPtr_Tests, AnOddAddressInEitherForm) {
    settle_heap();
    const int before = Bytes::alive.load();
    tracked_ptr<ByteHolder> holder = make_tracked<ByteHolder>();
    std::vector<box_ptr<char>> v(1);                                // a cell: unmanaged memory
    uintptr_t object = 0;
    off_frame([&] {
        tracked_ptr bytes = make_tracked<Bytes>();
        tracked_ptr<char> odd(&bytes->data[1]);
        ASSERT_EQ((uintptr_t)odd.get() & 1, 1u);
        box_ptr<char> on_stack = odd;                               // traced, on the stack
        EXPECT_TRUE(traced(on_stack));
        EXPECT_EQ(on_stack.get(), odd.get());
        *on_stack = 'X';
        EXPECT_EQ(bytes->data[1], 'X');
        EXPECT_TRUE(around_intact(*bytes));
        holder->p = odd;                                            // traced, in a managed object
        EXPECT_TRUE(traced(holder->p));
        EXPECT_EQ(holder->p.get(), odd.get());
        v[0] = odd;                                                 // a cell
        EXPECT_FALSE(traced(v[0]));
        EXPECT_EQ(v[0].get(), odd.get());
        EXPECT_TRUE(around_intact(*bytes));
        object = hide(bytes.get());
    });
    settle_heap();
    EXPECT_EQ(Bytes::alive.load(), before + 1);                     // kept by the managed object's word and the cell
    off_frame([&] {
        EXPECT_EQ(*holder->p, 'X');
        *v[0] = 'Y';
        EXPECT_EQ(*holder->p, 'Y');
        EXPECT_TRUE(around_intact(*(Bytes*)unhide(object)));
    });
    holder->p = nullptr;
    settle_heap();
    EXPECT_EQ(Bytes::alive.load(), before + 1);                     // the cell alone
    off_frame([&] {
        EXPECT_EQ(*v[0], 'Y');
        EXPECT_TRUE(around_intact(*(Bytes*)unhide(object)));
    });
    v[0] = nullptr;
    settle_heap();
    EXPECT_EQ(Bytes::alive.load(), before);
}

// A box_ptr destroyed in memory the collector still reads keeps nothing
// (review box-2026-10-17 D1): a std::optional<box_ptr> reset inside a
// managed object. The destructor nulls the traced word as ~tracked_ptr
// does; before, the dead word kept its target for the object's life
namespace {
    struct OptionalHolder {
        std::optional<box_ptr<Node>> p;
    };
}

TEST(BoxPtr_Tests, ADestroyedOneInAManagedObjectKeepsNothing) {
    settle_heap();
    const int before = Node::alive.load();
    tracked_ptr holder = make_tracked<OptionalHolder>();
    off_frame([&] {
        holder->p.emplace(make_tracked<Node>(1));
        EXPECT_TRUE(traced(*holder->p));
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    holder->p.reset();
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// A move from a box_ptr of a derived type leaves the source null, as a
// tracked_ptr's converting move does (review box-2026-10-17)
TEST(BoxPtr_Tests, AConvertingMoveLeavesTheSourceNull) {
    tracked_ptr foo = make_tracked<Foo>(1);
    for (bool unmanaged : {false, true}) {
        box_ptr<Foo> local = foo;
        auto* made = unmanaged ? new box_ptr<Foo>(foo) : nullptr;
        box_ptr<Foo>& source = unmanaged ? *made : local;
        box_ptr<Bar> moved(std::move(source));
        EXPECT_FALSE(source);
        EXPECT_EQ(moved.get(), static_cast<Bar*>(foo.get()));
        source = foo;
        box_ptr<Bar> assigned;
        assigned = std::move(source);
        EXPECT_FALSE(source);
        EXPECT_EQ(assigned.get(), static_cast<Bar*>(foo.get()));
        delete made;
    }
}

// The casts (owner 2026-10-17): aliases of the same object as tracked_ptr's,
// the result in the form of the place it is constructed in; null, a failed
// dynamic cast, up and down, const
namespace {
    struct CastHolder {
        box_ptr<Bar> bar;
        box_ptr<const Foo> foo;
    };
}

TEST(BoxPtr_Tests, TheCastsInEveryForm) {
    box_ptr<Foo> foo = make_tracked<Foo>(1);
    ASSERT_NE((void*)static_cast<Bar*>(foo.get()), (void*)foo.get());   // Bar at an offset of Foo
    box_ptr<Bar> up = static_pointer_cast<Bar>(foo);                // on the stack: traced
    EXPECT_TRUE(traced(up));
    EXPECT_EQ(up.get(), static_cast<Bar*>(foo.get()));               // the base at its offset
    EXPECT_TRUE(up == foo);
    box_ptr<Foo> down = static_pointer_cast<Foo>(up);
    EXPECT_EQ(down.get(), foo.get());
    box_ptr<Baz> wrong = dynamic_pointer_cast<Baz>(up);              // a Foo is no Baz
    EXPECT_FALSE(wrong);
    box_ptr<Foo> right = dynamic_pointer_cast<Foo>(up);
    EXPECT_EQ(right.get(), foo.get());
    box_ptr<const Foo> c = const_pointer_cast<const Foo>(foo);
    box_ptr<Foo> unc = const_pointer_cast<Foo>(c);
    EXPECT_EQ(unc.get(), foo.get());
    box_ptr<Foo> none;
    EXPECT_FALSE(static_pointer_cast<Bar>(none));
    EXPECT_FALSE(dynamic_pointer_cast<Baz>(box_ptr<Bar>()));
    EXPECT_FALSE(const_pointer_cast<const Foo>(none));
    tracked_ptr holder = make_tracked<CastHolder>();                // in a managed object: traced
    holder->bar = static_pointer_cast<Bar>(foo);
    holder->foo = const_pointer_cast<const Foo>(foo);
    EXPECT_TRUE(traced(holder->bar));
    EXPECT_EQ(holder->bar.get(), up.get());
    std::vector<box_ptr<Bar>> v;                                    // a std::vector: a cell
    v.push_back(static_pointer_cast<Bar>(foo));
    v.emplace_back(dynamic_pointer_cast<Bar>(foo));
    EXPECT_FALSE(traced(v[0]));
    EXPECT_FALSE(traced(v[1]));
    EXPECT_EQ(v[0].get(), up.get());
    EXPECT_EQ(v[1].get(), up.get());
    static_assert(noexcept(static_pointer_cast<Bar>(foo)) && noexcept(dynamic_pointer_cast<Baz>(up)) && noexcept(const_pointer_cast<const Foo>(foo)));
}
