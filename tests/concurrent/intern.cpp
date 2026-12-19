//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// intern: a pool where equal values share one managed object, held weakly;
// intern_string: the same for strings, the string being its own object.
#include <tests/types.h>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
    struct Point {
        int x, y;
        bool operator==(const Point&) const = default;
    };

    struct PointHash {
        size_t operator()(const Point& p) const noexcept {
            return size_t(p.x) * 1000003u + size_t(p.y);
        }
    };

    // A value that counts its objects: what the pool makes, what dies
    struct Counted {
        explicit Counted(int v) : value(v) { ++alive; }
        Counted(const Counted& o) : value(o.value) { ++alive; }
        ~Counted() { value = -1; --alive; }
        bool operator==(const Counted& o) const noexcept { return value == o.value; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    struct CountedHash {
        size_t operator()(const Counted& c) const noexcept {
            return std::hash<int>()(c.value);
        }
    };
}

TEST(Intern_Tests, EqualValuesShareTheObjectDifferentOnesDoNot) {
    concurrent::intern<Point, PointHash> pool;
    EXPECT_TRUE(pool.empty());
    tracked_ptr<const Point> a = pool.of({1, 2});
    tracked_ptr<const Point> b = pool.of({1, 2});
    tracked_ptr<const Point> c = pool.of({2, 1});
    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
    EXPECT_EQ(a->x, 1);
    EXPECT_EQ(c->y, 1);
    EXPECT_EQ(pool.size(), 2u);
    EXPECT_EQ(pool.find(Point{1, 2}), a);
    EXPECT_EQ(pool.find(Point{3, 3}), nullptr);
    pool.clear();
    EXPECT_TRUE(pool.empty());
    EXPECT_EQ(pool.find(Point{1, 2}), nullptr);
    EXPECT_NE(pool.of(Point{1, 2}), a);        // forgotten by the pool, alive where held: made again
    EXPECT_EQ(a->y, 2);
}

TEST(Intern_Tests, TheDefaultPoolIsOneForTheProgram) {
    using Points = concurrent::intern<Point, PointHash>;
    tracked_ptr<const Point> a = Points::make({7, 7});
    tracked_ptr<const Point> b = Points::pool().of({7, 7});
    EXPECT_EQ(a, b);
    EXPECT_EQ(Points::pool().find(Point{7, 7}), a);
    std::thread other([&] {                // the same pool from another thread
        EXPECT_EQ(Points::make(Point{7, 7}), a);
    });
    other.join();
}

TEST(Intern_Tests, ADeadObjectIsReplacedByANewOne) {
    settle_heap();
    const int before = Counted::alive.load();
    concurrent::intern<Counted, CountedHash> pool;
    tracked_ptr<const Counted> kept;
    uintptr_t dropped_address = 0;
    off_frame([&] {
        kept = pool.of(Counted(1));
        tracked_ptr<const Counted> dropped = pool.of(Counted(2));
        dropped_address = hide(dropped.get());
        EXPECT_EQ(pool.of(Counted(2)), dropped);
    });
    EXPECT_EQ(Counted::alive.load(), before + 2);
    EXPECT_EQ(pool.size(), 2u);
    settle_heap();
    EXPECT_EQ(Counted::alive.load(), before + 1);   // the pool did not keep it
    EXPECT_EQ(pool.size(), 2u);            // the dead entry not yet swept
    EXPECT_EQ(pool.find(Counted(2)), nullptr);      // and never found
    EXPECT_EQ(pool.find(Counted(1)), kept);
    tracked_ptr<const Counted> again = pool.of(Counted(2));   // a new object, entered beside the dead entry
    EXPECT_EQ(again->value, 2);
    EXPECT_EQ(Counted::alive.load(), before + 2);
    EXPECT_EQ(pool.of(Counted(2)), again);
    EXPECT_EQ(pool.size(), 3u);
    EXPECT_EQ(pool.sweep(), 1u);
    EXPECT_EQ(pool.size(), 2u);
    EXPECT_EQ(pool.sweep(), 0u);
    (void)dropped_address;
}

TEST(Intern_Tests, TheInsertionsSweepTheDeadEntriesByThemselves) {
    settle_heap();
    concurrent::intern<Counted, CountedHash> pool;
    off_frame([&] {
        for (int i = 0; i < 300; ++i) {
            pool.of(Counted(i));          // made and dropped at once
        }
    });
    settle_heap();
    const auto before = pool.size();
    EXPECT_GT(before, 0u);
    off_frame([&] {
        for (int i = 1000; i < 1600; ++i) {   // more insertions than entries: a sweep ran
            pool.of(Counted(i));
        }
    });
    EXPECT_LT(pool.size(), before + 600);
    settle_heap();
    pool.sweep();
    EXPECT_TRUE(pool.empty());
}

TEST(Intern_Tests, StringsAreTheirOwnObjects) {
    string a = concurrent::intern_string("alpha");
    string b = concurrent::intern_string("alpha");
    string c = concurrent::intern<string>::make(std::string("alpha"));
    string d = concurrent::intern_string("beta");
    EXPECT_EQ(a.object(), b.object());     // one object for the value
    EXPECT_EQ(a.object(), c.object());
    EXPECT_NE(a.object(), d.object());
    EXPECT_EQ(a, "alpha");
    EXPECT_EQ(d, "beta");
    string own("gamma");                   // a string passed in enters as it is, Java's String.intern
    string got = concurrent::intern<string>::make(own);
    EXPECT_EQ(got.object(), own.object());
    EXPECT_EQ(concurrent::intern<string>::make(std::string_view("gamma")).object(), own.object());
    string empty = concurrent::intern_string("");      // the empty string is null: one value, no object, never entered
    EXPECT_EQ(empty.object(), nullptr);
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(concurrent::intern<string>::pool().find("").object(), nullptr);
    EXPECT_EQ(concurrent::intern<string>::pool().find("alpha").object(), a.object());
    EXPECT_EQ(concurrent::intern<string>::pool().find("delta").object(), nullptr);
    std::string longer(3000, 'x');         // a string of a large class, an object still
    string l1 = concurrent::intern_string(longer);
    string l2 = concurrent::intern_string(longer);
    EXPECT_EQ(l1.object(), l2.object());
    EXPECT_EQ(l1.size(), 3000u);
}

TEST(Intern_Tests, AStringPresentIsInternedFromAViewWithoutATemporary) {
    string a = concurrent::intern_string("present");
    collector::force_collect(true);
    const auto before = collector::get_statistics().live_bytes;
    for (int i = 0; i < 10000; ++i) {
        string s = concurrent::intern_string("present");
        if (s.object() != a.object()) {
            ADD_FAILURE() << "another object";
            break;
        }
        std::string_view view = "present";
        if (concurrent::intern<string>::make(view).object() != a.object()) {
            ADD_FAILURE() << "another object from a view";
            break;
        }
    }
    EXPECT_LE(collector::get_statistics().live_bytes, before);   // no string made for the search (a sweep meanwhile can only lower the count)
}

TEST(Intern_Tests, ADeadStringIsMadeAgain) {
    settle_heap();
    concurrent::intern<string> pool;
    uintptr_t old_object = 0;
    off_frame([&] {
        string s = pool.of("transient");
        old_object = hide(s.object());
        EXPECT_EQ(pool.of(std::string_view("transient")).object(), s.object());
    });
    settle_heap();
    EXPECT_EQ(pool.size(), 1u);
    EXPECT_EQ(pool.find("transient").object(), nullptr);   // dead: not found
    string again = pool.of("transient");  // a new string
    EXPECT_EQ(again, "transient");
    EXPECT_EQ(pool.of("transient").object(), again.object());
    EXPECT_EQ(pool.size(), 2u);
    EXPECT_EQ(pool.sweep(), 1u);
    EXPECT_EQ(pool.size(), 1u);
    (void)old_object;
}

// A string past the size classes lies in a managed buffer, not in an
// object: the pool's weak pointer to it is made from the string's own
// word (a raw pointer to a buffer is refused by tracked_ptr's constructor
// in a build with assertions). Interned twice it is one object, found,
// entered as it is when passed in, and made again once it has died.
// The lock of the entry builds its pointer under the hazard pointer,
// whose assertion takes the start of a buffer as well as an object
// (tracked_ptr.h, the OnRegisteredThread constructor; DESIGN 673).
TEST(Intern_Tests, AStringPastTheSizeClasses) {
    settle_heap();
    const std::string chars(200000, 'b');
    concurrent::intern<string> pool;
    string a = pool.of(chars);
    ASSERT_FALSE(detail::Page::is_object(a.object()));   // a buffer: the case this test is about
    string b = pool.of(chars);
    EXPECT_EQ(a.object(), b.object());
    EXPECT_EQ(a.size(), chars.size());
    EXPECT_EQ(a, chars);
    EXPECT_EQ(pool.find(chars).object(), a.object());
    EXPECT_EQ(concurrent::intern_string(chars).object(), concurrent::intern_string(chars).object());   // the default pool
    string own(std::string(200000, 'c'));
    EXPECT_EQ(pool.of(own).object(), own.object());   // a string passed in enters as it is
    EXPECT_EQ(pool.size(), 2u);
    uintptr_t old_object = 0;
    off_frame([&] {
        string s = pool.of(std::string(200000, 'd'));
        old_object = hide(s.object());
        EXPECT_EQ(pool.of(std::string(200000, 'd')).object(), s.object());
    });
    settle_heap();
    EXPECT_EQ(pool.find(std::string(200000, 'd')).object(), nullptr);   // dead: not found
    string again = pool.of(std::string(200000, 'd'));   // a new string
    EXPECT_EQ(again, std::string(200000, 'd'));
    EXPECT_EQ(pool.of(std::string(200000, 'd')).object(), again.object());
    EXPECT_EQ(pool.sweep(), 1u);
    EXPECT_EQ(pool.size(), 3u);
    (void)old_object;
}

TEST(Intern_Tests, APoolInsideAManagedObject) {
    struct Holder {
        concurrent::intern<Point, PointHash> points;
        concurrent::intern<string> names;
    };
    tracked_ptr h = make_tracked<Holder>();
    tracked_ptr<const Point> p = h->points.of({4, 5});
    EXPECT_EQ(h->points.of(Point{4, 5}), p);
    EXPECT_EQ(h->names.of("x").object(), h->names.of("x").object());
    EXPECT_EQ(h->points.size(), 1u);
    EXPECT_EQ(h->names.size(), 1u);
}

// Many threads intern the same few values at once, on a pool of their own
// and on the default one, while the collector runs: every result of a
// value is the one object, whichever thread made it
TEST(Intern_Tests, ManyThreadsInternTheSameFewValues) {
    const int threads = 8;
    const int values = 10;
    const int rounds = 2000;
    off_frame([&] {
        concurrent::intern<Point, PointHash> pool;
        vector<vector<tracked_ptr<const Point>>> got(threads);   // one per value per thread, held: the objects stay alive
        vector<vector<string>> names(threads);
        for (int t = 0; t < threads; ++t) {   // sized before the threads start: no buffer grows under a collection
            got[t].resize(values);
            names[t].resize(values);
        }
        std::vector<std::thread> ws;
        sgcl::atomic<bool> bad = {false};
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                for (int r = 0; r < rounds; ++r) {
                    for (int v = 0; v < values; ++v) {
                        tracked_ptr<const Point> p = pool.of({v, v * 2});
                        if (p->x != v || p->y != v * 2) {
                            bad = true;
                        }
                        if (!got[t][v]) {
                            got[t][v] = p;
                        } else if (got[t][v] != p) {
                            bad = true;    // the object changed while held: two objects for one value
                        }
                        string s = concurrent::intern_string("value-" + std::to_string(v));
                        if (names[t][v].empty()) {
                            names[t][v] = s;
                        } else if (names[t][v].object() != s.object()) {
                            bad = true;
                        }
                    }
                    if (r % 500 == 499 && t == 0) {
                        collector::force_collect();
                    }
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_FALSE(bad.load());
        for (int v = 0; v < values; ++v) {
            for (int t = 1; t < threads; ++t) {
                EXPECT_EQ(got[t][v], got[0][v]);
                EXPECT_EQ(names[t][v].object(), names[0][v].object());
            }
            EXPECT_EQ(pool.find(Point{v, v * 2}), got[0][v]);
        }
        EXPECT_EQ(pool.size(), size_t(values));
    });
}

// Threads let go at once on a fresh pool make its buckets' dummies
// together: a thread that finds a slot another one has just filled reads
// the dummy through the slot (split_list.h, _search_with: a relaxed load
// and an acquire fence, paired with the release of the slot's exchange).
// What a lookup reads of that dummy is what its maker wrote: every value
// is one object. The thread sanitizer models no fence, so in its build this
// is the check that the pairing is told to it (DESIGN 949: before it, the
// fill of a slot raced with the read of the dummy's link)
TEST(Intern_Tests, ThreadsFillingTheBucketsOfAFreshPoolTogether) {
    const int threads = 4;
    const int values = 64;   // past the initial 16 buckets: the array doubles under the threads too
    const int pools = 64;
    off_frame([&] {
        for (int round = 0; round < pools; ++round) {
            concurrent::intern<Point, PointHash> pool;
            vector<vector<tracked_ptr<const Point>>> got(threads);
            for (int t = 0; t < threads; ++t) {   // sized before the threads start: no buffer grows under them
                got[t].resize(values);
            }
            sgcl::atomic<int> ready = {0};
            std::vector<std::thread> ws;
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] {
                    ready.fetch_add(1);
                    while (ready.load() < threads) {
                    }
                    for (int i = 0; i < values; ++i) {
                        const int v = (i + t * 7) % values;   // the threads meet in the buckets in different orders
                        got[t][v] = pool.of({v, -v});
                    }
                });
            }
            for (auto& w : ws) {
                w.join();
            }
            for (int v = 0; v < values; ++v) {
                ASSERT_TRUE(got[0][v]);
                EXPECT_EQ(got[0][v]->x, v);
                EXPECT_EQ(got[0][v]->y, -v);
                for (int t = 1; t < threads; ++t) {
                    EXPECT_EQ(got[t][v], got[0][v]);
                }
            }
            EXPECT_EQ(pool.size(), size_t(values));
        }
    });
}

// Threads intern values they drop at once, a few kept, in two rounds with
// a collection between. Guarded: a pool whose objects die under it grows
// without bound unless its inserting threads sweep it (README: one
// insertion in as many as the pool has entries runs a sweep), under the
// other threads. Nothing here rests on the collector running by itself:
// the first round's dropped objects are found dead by the two full
// collections the test requests and waits for, and every value is new, so
// each of the N calls of a round is an insertion: the last sweep of the
// first round left at most I entries (I the insertions before its end),
// at least N - I came after it, and the second round's N bring the count
// to 2N - I >= I, so an insertion of the second round sweeps and drops the
// first round's dead entries. Settled, the pool holds one live object per
// kept value
TEST(Intern_Tests, ManyThreadsInternValuesTheyDrop) {
    settle_heap();
    const int before = Counted::alive.load();
    const int threads = 8;
    const int per_thread = 3000;
    concurrent::intern<Counted, CountedHash> pool;
    vector<tracked_ptr<const Counted>> kept;
    off_frame([&] {
        concurrent::queue<tracked_ptr<const Counted>> kept_by_threads;   // what the threads keep, handed over
        auto round = [&](int base) {
            std::vector<std::thread> ws;
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] {
                    for (int i = 0; i < per_thread; ++i) {
                        int v = base + i * threads + t;   // a value of its own per thread: as many insertions as values
                        tracked_ptr<const Counted> p = pool.of(Counted(v));
                        if (p->value != v) {
                            ADD_FAILURE() << "wrong object";
                        }
                        if (i % 300 == 0) {
                            kept_by_threads.push(p);
                        }
                        if (i % 500 == 499 && t == 0) {
                            collector::force_collect();
                        }
                    }
                });
            }
            for (auto& w : ws) {
                w.join();
            }
        };
        round(0);
        collector::force_collect(true);    // the dropped objects of the first round are dead
        collector::force_collect(true);
        const size_t first = pool.size();
        round(threads * per_thread);
        EXPECT_LT(pool.size(), first + size_t(threads * per_thread));   // the count swept in the second round (above)
        while (auto p = kept_by_threads.try_pop()) {
            kept.push_back(*p);
        }
    });
    settle_heap();
    pool.sweep();
    std::set<int> values;
    for (auto& p : kept) {
        values.insert(p->value);
        EXPECT_EQ(pool.find(*p), p);       // the kept ones are the pool's
    }
    EXPECT_EQ(pool.size(), values.size());
    EXPECT_EQ(Counted::alive.load(), before + (int)values.size());   // one object per value
    std::set<uintptr_t> objects;
    for (auto& p : kept) {
        objects.insert(hide(p.get()));
    }
    EXPECT_EQ(objects.size(), values.size());
}

// Boundaries (DESIGN 408)

#if defined(__unix__) || defined(__APPLE__)
namespace {
    // Characters past what a string holds (string::max_size(), 4 GiB - 1)
    // without the memory: one small file mapped again and again over a
    // reserved range, every byte readable, a few pages resident
    class LongCharacters {
    public:
        LongCharacters() {
            char name[] = "/tmp/sgcl_intern_XXXXXX";
            int fd = mkstemp(name);
            if (fd < 0) {
                return;
            }
            unlink(name);
            if (ftruncate(fd, off_t(Chunk)) == 0) {
                void* base = mmap(nullptr, Total, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
                if (base != MAP_FAILED) {
                    _base = static_cast<char*>(base);
                    for (size_t off = 0; off < Total && _base; off += Chunk) {
                        if (mmap(_base + off, Chunk, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED) {
                            munmap(_base, Total);
                            _base = nullptr;
                        }
                    }
                }
            }
            close(fd);
        }

        LongCharacters(const LongCharacters&) = delete;

        ~LongCharacters() {
            if (_base) {
                munmap(_base, Total);
            }
        }

        // max_size() + 1 characters, all zero, or an empty view when the
        // mapping failed
        std::string_view past_the_limit() const {
            return _base ? std::string_view(_base, size_t(string::max_size()) + 1) : std::string_view();
        }

    private:
        static constexpr size_t Chunk = size_t(1) << 20;
        static constexpr size_t Total = (size_t(UINT32_MAX) + 1 + Chunk) / Chunk * Chunk;

        char* _base = nullptr;
    };
}

// Characters past the 4 GiB a string holds: no string of them can be
// made, so interning them throws length_error, as a string made of them
// would (intern_string.md, of.md), the pool as it was; a search for them
// finds nothing
TEST(Intern_Tests, CharactersPastTheStringLimit) {
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    GTEST_SKIP() << "4 GiB of reads under the thread sanitizer";
#endif
#endif
    LongCharacters chars;
    std::string_view past = chars.past_the_limit();
    ASSERT_FALSE(past.empty()) << "the mapping of the characters failed";
    const size_t before = concurrent::intern<string>::pool().size();
    EXPECT_THROW(concurrent::intern_string(past), length_error);
    concurrent::intern<string> pool;
    EXPECT_THROW(pool.of(past), length_error);
    EXPECT_EQ(pool.find(past).object(), nullptr);
    EXPECT_TRUE(pool.empty());
    EXPECT_EQ(concurrent::intern<string>::pool().size(), before);
}
#endif

// The pool's own object as the argument: the value of an interned object
// interned again is that object; reserve and sweep at their ends
TEST(Intern_Tests, ItsOwnObjectAsTheArgument) {
    concurrent::intern<Point, PointHash> pool;
    pool.reserve(0);
    EXPECT_EQ(pool.sweep(), 0u);
    tracked_ptr<const Point> a = pool.of({1, 2});
    EXPECT_EQ(pool.of(*a), a);
    EXPECT_EQ(pool.find(*a), a);
    EXPECT_EQ(pool.size(), 1u);
    concurrent::intern<string> strings;
    string s = strings.of(string(std::string(64, 's')));
    EXPECT_EQ(strings.of(s).object(), s.object());
    EXPECT_EQ(strings.of(std::string_view(s)).object(), s.object());   // a view of the interned string itself
    EXPECT_EQ(strings.size(), 1u);
}

namespace {
    // One hash for every value: a lookup walks the entries of the other
    // values of the hash, each locked and compared, before the one it
    // seeks or past all of them (DESIGN 689: the walk locks an entry into
    // the handle it hands out, so a live entry of another value is held
    // there when the walk goes on)
    struct OneHash {
        using is_transparent = void;

        template<class V>
        size_t operator()(const V&) const noexcept {
            return 42;
        }
    };
}

// Values of one hash: each found as itself, a value absent finds none of
// the others (the handle the walk locked them into is not handed out),
// and of an absent one makes it; a pool never used finds nothing (its
// bucket has no dummy yet: the first lookup makes it)
TEST(Intern_Tests, ValuesOfOneHashAreToldApart) {
    concurrent::intern<Point, OneHash> pool;
    EXPECT_EQ(pool.find(Point{0, 0}), nullptr);
    EXPECT_TRUE(pool.empty());
    vector<tracked_ptr<const Point>> made;
    for (int i = 0; i < 64; ++i) {
        made.push_back(pool.of({i, -i}));
    }
    EXPECT_EQ(pool.size(), 64u);
    for (int i = 0; i < 64; ++i) {
        EXPECT_EQ(pool.of({i, -i}), made[size_t(i)]);
        EXPECT_EQ(pool.find(Point{i, -i}), made[size_t(i)]);
    }
    EXPECT_EQ(pool.find(Point{64, 0}), nullptr);   // past every live entry of the hash
    EXPECT_EQ(pool.find(Point{0, 1}), nullptr);
    tracked_ptr<const Point> extra = pool.of({64, 0});
    EXPECT_EQ(extra->x, 64);
    EXPECT_EQ(extra->y, 0);
    EXPECT_EQ(pool.size(), 65u);
    EXPECT_EQ(pool.find(Point{64, 0}), extra);
}

// Strings of one hash with a dead one among them: the dead entry is
// passed, the live ones are not taken for it, and it is made again beside
// its dead entry; a lookup of the empty view finds nothing
TEST(Intern_Tests, StringsOfOneHashWithADeadOneAmongThem) {
    settle_heap();
    concurrent::intern<string, OneHash> pool;
    EXPECT_TRUE(pool.find(std::string_view("a")).empty());
    string a = pool.of(std::string_view("a"));
    uintptr_t old_object = 0;
    off_frame([&] {
        string s = pool.of(std::string_view("dead"));
        old_object = hide(s.object());
    });
    string b = pool.of(std::string_view("b"));
    settle_heap();
    EXPECT_EQ(pool.size(), 3u);
    EXPECT_TRUE(pool.find(std::string_view("dead")).empty());   // dead: none of the live ones of its hash either
    EXPECT_EQ(pool.find(std::string_view("a")).object(), a.object());
    EXPECT_EQ(pool.of(std::string_view("b")).object(), b.object());
    EXPECT_TRUE(pool.find(std::string_view("c")).empty());
    EXPECT_TRUE(pool.find(std::string_view("")).empty());
    string again = pool.of(std::string_view("dead"));
    EXPECT_EQ(again, "dead");
    EXPECT_EQ(pool.of(std::string_view("dead")).object(), again.object());
    EXPECT_EQ(pool.find(std::string_view("dead")).object(), again.object());
    EXPECT_EQ(pool.size(), 4u);
    EXPECT_EQ(pool.sweep(), 1u);
    EXPECT_EQ(pool.find(std::string_view("dead")).object(), again.object());
    (void)old_object;
}

// Values entered while the table doubles, then looked up: the buckets of
// the new arrays get their dummies from the lookups (find and of alike),
// and every value is found as the object it was made as
TEST(Intern_Tests, LookupsAfterTheTableGrew) {
    concurrent::intern<string> pool;
    vector<string> made;
    const int count = 5000;   // past several doublings of the 16 buckets a table starts with
    for (int i = 0; i < count; ++i) {
        made.push_back(pool.of("grown-" + std::to_string(i)));
    }
    EXPECT_EQ(pool.size(), size_t(count));
    for (int i = count - 1; i >= 0; --i) {
        std::string chars = "grown-" + std::to_string(i);
        if (pool.find(chars).object() != made[size_t(i)].object() || pool.of(chars).object() != made[size_t(i)].object()) {
            ADD_FAILURE() << "value " << i << " not found as itself";
            break;
        }
    }
    EXPECT_TRUE(pool.find("grown-" + std::to_string(count)).empty());
    EXPECT_EQ(pool.size(), size_t(count));
}
