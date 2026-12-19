//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cost of a string kept in managed objects: sgcl::string (immutable, one
// word to an object of exactly its size, no destructor) against
// std::string (a small buffer inside, a heap buffer past it).
//   string <sgcl|std> [op=make|copy|hash1|hashn|sweep|substr|trim|whole|plus_slice_lit|plus_str_slice] [len=10]
//   make: 2 M strings made from tokens of a text buffer, each stored in a node
//   copy: 2 M strings copied from one node to another, in order
// make and copy store into 2 M old nodes right after a full collection, and
// the first store into an old object after a collection takes the barrier's
// slow path (its state and its card): the loop runs four passes, the nodes
// emptied between them outside the timing, and ns/op is the mean of the
// last three, the steady state; first_pass is the first, for analysis only.
//   hash1: 2 M strings each hashed once, as a map key would be
//   hashn: 2 M strings each hashed eight times in a row (a string used as a key again and again)
//   sweep: 2 M nodes holding a string dropped: the full collection that frees them
//   substr: 2 M pieces [1, len - 1) of the strings, each kept in a node
//     (sgcl: a slice of the string's object, DESIGN 642; std: a copy)
//   trim: 2 M strings with a space at both ends trimmed, each kept in a node
//   whole: 2 M strings made of the whole slice of a string, each kept in a
//     node (sgcl: the same object, DESIGN 642 and, past the size classes,
//     679; std: a copy)
//   build_char, build_piece: strings of len characters built one character
//     at a time or in pieces of 16, as many as 32 MiB of text per pass, each
//     finished string kept in one of 1024 nodes in turn (DESIGN 893). sgcl:
//     detail::StringBuilder, a new one per string; std: a std::string grown
//     by push_back or append and copied into a string at the end (the form
//     the builder replaces); concat (this op only): string + a character or
//     a piece, each + a new string, as many strings as 512 MiB of copying
//     allows (at least one). ns/op is per string, the mean of the last
//     three of four passes; first_pass the first.
//   plus_slice_lit, plus_str_slice: 2 M strings of a piece of len characters
//     (the characters [1, len + 1) of a string of len + 2) with a literal
//     after it, piece + ".jpg", or after a kept string, "prefix:" + piece,
//     each new string kept in a node (DESIGN 984). sgcl: the piece a
//     string_slice of the string's object, + a new string made once; std:
//     a std::string_view of the std::string, a std::string reserved at the
//     sum and appended to. 2 M strings, fewer where 256 MB of text holds
//     fewer (len 300: 888 k); ns/op the mean of the last three of four
//     passes, first_pass the first. The same op in benchmarks/go/string.
// Past 1000 characters the count is what 256 MB of text holds (at least 16),
// so that a long string (70 000, 1 000 000 characters) fits in memory.
// Prints nanoseconds per operation (sweep: milliseconds for the cycle).
// The same shape in benchmarks/go/string and benchmarks/java/Strings.java.
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core.h>
#include <src/core/detail/string_builder.h>
#include <algorithm>
#include <cstring>
#include <random>
#include <string>
namespace {
    long count = 2'000'000;   // main: fewer past 1000 characters
    const int passes = 4;
    double first_pass = -1;   // make and copy: the first pass, printed apart

    // passes of `body` over the nodes, `empty` run between them untimed;
    // returns the mean of every pass after the first (ns per element)
    template<class Empty, class Body>
    double steady(Empty empty, Body body) {
        double sum = 0;
        for (int p = 0; p < passes; ++p) {
            if (p > 0) {
                empty();
            }
            auto t0 = bench::Clock::now();
            body();
            double ns = bench::seconds_since(t0) / count * 1e9;
            if (p == 0) {
                first_pass = ns;
            } else {
                sum += ns;
            }
        }
        return sum / (passes - 1);
    }

    template<class S>
    struct Node {
        S s;
    };

    // What a piece of a string is: a slice of the same object in sgcl, a
    // std::string of its own in std
    template<class S>
    struct PieceOf {
        using type = sgcl::string_slice;
    };
    template<>
    struct PieceOf<std::string> {
        using type = std::string;
    };

    template<class S>
    struct Piece {
        typename PieceOf<S>::type p;
    };

    template<class S>
    auto trimmed(const S& s) {
        if constexpr(std::is_same_v<S, std::string>) {
            auto from = s.find_first_not_of(' ');
            return from == std::string::npos ? std::string() : s.substr(from, s.find_last_not_of(' ') + 1 - from);
        } else {
            return s.trim();
        }
    }

    // A string of the whole of a string: of its slice in sgcl, of its view in std
    template<class S>
    S whole_of(const S& s) {
        if constexpr(std::is_same_v<S, std::string>) {
            return std::string(std::string_view(s));
        } else {
            return S(s.as_slice());
        }
    }

    std::vector<char> text(size_t len) {
        std::vector<char> buffer(count * len);
        std::mt19937_64 rng(1);
        for (auto& c : buffer) {
            c = (char)('a' + rng() % 26);
        }
        return buffer;
    }

    template<class S>
    S make(const char* tok, size_t len) {
        if constexpr(std::is_same_v<S, std::string>) {
            return std::string(tok, len);
        } else {
            return S(std::string_view(tok, len));
        }
    }

    template<class S>
    double run(const char* op, size_t len) {
        auto buffer = text(len);
        sgcl::vector<sgcl::tracked_ptr<Node<S>>> nodes;
        for (long i = 0; i < count; ++i) {
            nodes.push_back(sgcl::make_tracked<Node<S>>());
        }
        if (!std::strcmp(op, "make")) {
            sgcl::collector::force_collect(true);
            return steady([&] {
                for (long i = 0; i < count; ++i) {
                    nodes[i]->s = S();
                }
            }, [&] {
                for (long i = 0; i < count; ++i) {
                    nodes[i]->s = make<S>(&buffer[i * len], len);
                }
            });
        }
        for (long i = 0; i < count; ++i) {
            nodes[i]->s = make<S>(&buffer[i * len], len);
        }
        if (!std::strcmp(op, "copy") || !std::strcmp(op, "whole")) {
            const bool whole = op[0] == 'w';
            sgcl::vector<sgcl::tracked_ptr<Node<S>>> targets;
            for (long i = 0; i < count; ++i) {
                targets.push_back(sgcl::make_tracked<Node<S>>());
            }
            sgcl::collector::force_collect(true);
            bench::GcLine gc;   // over every pass, the untimed ones between them included
            double ns = steady([&] {
                for (long i = 0; i < count; ++i) {
                    targets[i]->s = S();
                }
            }, [&] {
                if (whole) {
                    for (long i = 0; i < count; ++i) {
                        targets[i]->s = whole_of(nodes[i]->s);
                    }
                } else {
                    for (long i = 0; i < count; ++i) {
                        targets[i]->s = nodes[i]->s;
                    }
                }
            });
            gc.print(op, double(count) * passes);
            return ns;
        }
        if (!std::strcmp(op, "hash1") || !std::strcmp(op, "hashn")) {
            std::hash<S> h;
            size_t sum = 0;
            const int times = op[4] == 'n' ? 8 : 1;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < count; ++i) {
                for (int k = 0; k < times; ++k) {
                    sum += h(nodes[i]->s);
                }
            }
            auto ns = bench::seconds_since(t0) / count / times * 1e9;
            return sum == 1 ? 0 : ns;
        }
        if (!std::strcmp(op, "substr") || !std::strcmp(op, "trim")) {
            const bool trim = op[0] == 't';
            if (trim) {
                std::string padded(len + 2, ' ');
                for (long i = 0; i < count; ++i) {
                    std::copy_n(&buffer[i * len], len, &padded[1]);
                    nodes[i]->s = make<S>(padded.data(), len + 2);
                }
            }
            sgcl::vector<sgcl::tracked_ptr<Piece<S>>> pieces;
            for (long i = 0; i < count; ++i) {
                pieces.push_back(sgcl::make_tracked<Piece<S>>());
            }
            sgcl::collector::force_collect(true);
            return steady([&] {
                for (long i = 0; i < count; ++i) {
                    pieces[i]->p = {};
                }
            }, [&] {
                for (long i = 0; i < count; ++i) {
                    pieces[i]->p = trim ? trimmed(nodes[i]->s) : nodes[i]->s.substr(1, len - 2);
                }
            });
        }
        if (!std::strcmp(op, "sweep")) {
            sgcl::collector::force_collect(true);
            nodes.clear();
            auto t0 = bench::Clock::now();
            sgcl::collector::force_collect(true);
            return bench::seconds_since(t0) * 1e3;
        }
        return 0;
    }
}

namespace {
    // The piece and the + of plus_slice_lit and plus_str_slice
    template<class S>
    struct PlusOf {
        using piece = sgcl::string_slice;
        static piece piece_of(const S& s, size_t len) { return s.substr(1, len); }
        static bool shares(const piece& p, const S& s) { return p.owner() && p.data() == s.data() + 1; }
        static S lit(const piece& p) { return p + ".jpg"; }
        static S str(const S& prefix, const piece& p) { return prefix + p; }
    };
    template<>
    struct PlusOf<std::string> {
        using piece = std::string_view;
        static piece piece_of(const std::string& s, size_t len) { return std::string_view(s).substr(1, len); }
        static bool shares(const piece& p, const std::string& s) { return p.data() == s.data() + 1; }
        static std::string lit(const piece& p) {
            std::string r;
            r.reserve(p.size() + 4);
            r.append(p).append(".jpg");
            return r;
        }
        static std::string str(const std::string& prefix, const piece& p) {
            std::string r;
            r.reserve(prefix.size() + p.size());
            r.append(prefix).append(p);
            return r;
        }
    };

    template<class S>
    double plus(const char* op, size_t len) {
        using P = PlusOf<S>;
        const bool lit = !std::strcmp(op, "plus_slice_lit");
        const size_t whole = len + 2;
        auto buffer = text(whole);
        sgcl::vector<S> owners;   // the strings the pieces lie in (sgcl: kept by the pieces as well)
        owners.reserve(size_t(count));
        sgcl::vector<typename P::piece> pieces;   // sgcl: string_slice, std: std::string_view
        for (long i = 0; i < count; ++i) {
            owners.push_back(make<S>(&buffer[size_t(i) * whole], whole));
        }
        for (long i = 0; i < count; ++i) {
            pieces.push_back(P::piece_of(owners[size_t(i)], len));
            if (pieces.back().size() != len || !P::shares(pieces.back(), owners[size_t(i)])) {
                std::fprintf(stderr, "string: %s: a piece that is not %zu characters of its string\n", op, len);
                std::exit(1);
            }
        }
        const S prefix = make<S>("prefix:", 7);
        sgcl::vector<sgcl::tracked_ptr<Node<S>>> targets;
        for (long i = 0; i < count; ++i) {
            targets.push_back(sgcl::make_tracked<Node<S>>());
        }
        sgcl::collector::force_collect(true);
        size_t sum = 0;
        double ns = steady([&] {
            for (long i = 0; i < count; ++i) {
                targets[size_t(i)]->s = S();
            }
        }, [&] {
            if (lit) {
                for (long i = 0; i < count; ++i) {
                    targets[size_t(i)]->s = P::lit(pieces[size_t(i)]);
                }
            } else {
                for (long i = 0; i < count; ++i) {
                    targets[size_t(i)]->s = P::str(prefix, pieces[size_t(i)]);
                }
            }
            sum += targets[size_t(count - 1)]->s.size();
        });
        if (sum != size_t(passes) * (len + (lit ? 4 : 7))) {
            std::fprintf(stderr, "string: %s: a result of the wrong size\n", op);
            std::exit(1);
        }
        return ns;
    }

    constexpr size_t BuildPiece = 16;

    // One string of len characters from src (len + BuildPiece readable)
    template<int Variant>
    SGCL_NOINLINE sgcl::string built(const char* src, size_t len, bool by_char) {
        if constexpr (Variant == 0) {
            sgcl::detail::StringBuilder b;
            if (by_char) {
                for (size_t i = 0; i < len; ++i) {
                    b.append(src[i]);
                }
            } else {
                for (size_t i = 0; i < len; i += BuildPiece) {
                    b.append(std::string_view(src + i, std::min(BuildPiece, len - i)));
                }
            }
            return b.finish();
        } else if constexpr (Variant == 1) {
            std::string b;
            if (by_char) {
                for (size_t i = 0; i < len; ++i) {
                    b.push_back(src[i]);
                }
            } else {
                for (size_t i = 0; i < len; i += BuildPiece) {
                    b.append(src + i, std::min(BuildPiece, len - i));
                }
            }
            return sgcl::string(b);
        } else {
            sgcl::string b;
            if (by_char) {
                for (size_t i = 0; i < len; ++i) {
                    b = b + std::string_view(src + i, 1);
                }
            } else {
                for (size_t i = 0; i < len; i += BuildPiece) {
                    b = b + std::string_view(src + i, std::min(BuildPiece, len - i));
                }
            }
            return b;
        }
    }

    template<int Variant>
    double build(size_t len, bool by_char) {
        long strings = long((size_t(32) << 20) / len);
        if (Variant == 2) {
            const double copied = double(len) * double(len) / 2 / (by_char ? 1 : BuildPiece);
            strings = std::max<long>(1, std::min<long>(strings, long(double(size_t(512) << 20) / copied)));
        }
        count = strings;
        std::vector<char> source(len + BuildPiece + 4096);
        std::mt19937_64 rng(1);
        for (auto& c : source) {
            c = (char)('a' + rng() % 26);
        }
        sgcl::vector<sgcl::tracked_ptr<Node<sgcl::string>>> nodes;
        for (int i = 0; i < 1024; ++i) {
            nodes.push_back(sgcl::make_tracked<Node<sgcl::string>>());
        }
        size_t sum = 0;
        double ns = steady([] {}, [&] {
            for (long i = 0; i < strings; ++i) {
                auto& node = nodes[size_t(i) & 1023];
                node->s = built<Variant>(source.data() + (size_t(i) * 61) % 4096, len, by_char);
                sum += node->s.size();
            }
        });
        if (sum != size_t(strings) * len * passes) {
            std::fprintf(stderr, "string: a built string of the wrong size\n");
            std::exit(1);
        }
        return ns;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "make";
    const bool building = !std::strcmp(op, "build_char") || !std::strcmp(op, "build_piece");
    if (!bench::has_variant(variant, {"sgcl", "std"}) && !(building && !std::strcmp(variant, "concat"))) {
        std::fprintf(stderr, "usage: string <sgcl|std> [make|copy|hash1|hashn|sweep|substr|trim|whole|plus_slice_lit|plus_str_slice] [len]\n"
                             "       string <sgcl|std|concat> <build_char|build_piece> [len]\n");
        return 2;
    }
    const bool adding = !std::strcmp(op, "plus_slice_lit") || !std::strcmp(op, "plus_str_slice");
    if (!building && !adding && !bench::has_variant(op, {"make", "copy", "hash1", "hashn", "sweep", "substr", "trim", "whole"})) {
        std::fprintf(stderr, "string: unknown op %s\n", op);
        return 2;
    }
    size_t len = argc > 3 ? (size_t)std::atoi(argv[3]) : 10;
    if (building) {
        if (len == 0) {
            std::fprintf(stderr, "string: a build of no characters\n");
            return 2;
        }
        const bool by_char = op[6] == 'c';
        double v = !std::strcmp(variant, "sgcl") ? build<0>(len, by_char) : !std::strcmp(variant, "std") ? build<1>(len, by_char) : build<2>(len, by_char);
        std::printf("%s op=%s len=%zu strings=%ld ns/op=%.2f ns/char=%.3f first_pass=%.2f\n", variant, op, len, count, v, v / double(len), first_pass);
        return 0;
    }
    if (adding) {
        if (len == 0) {
            std::fprintf(stderr, "string: a piece of no characters\n");
            return 2;
        }
        count = std::min<long>(count, std::max<long>(16, long((size_t(256) << 20) / (len + 2))));
        double v = !std::strcmp(variant, "sgcl") ? plus<sgcl::string>(op, len) : plus<std::string>(op, len);
        std::printf("%s op=%s len=%zu ns/op=%.2f first_pass=%.2f\n", variant, op, len, v, first_pass);
        return 0;
    }
    if (len > 1000) {
        count = std::max<long>(16, long((size_t(256) << 20) / len));
    }
    double v = !std::strcmp(variant, "sgcl") ? run<sgcl::string>(op, len) : run<std::string>(op, len);
    if (!std::strcmp(op, "sweep")) {
        std::printf("%s op=%s len=%zu ms=%.1f\n", variant, op, len, v);
    } else if (first_pass >= 0) {
        std::printf("%s op=%s len=%zu ns/op=%.2f first_pass=%.2f\n", variant, op, len, v, first_pass);
    } else {
        std::printf("%s op=%s len=%zu ns/op=%.2f\n", variant, op, len, v);
    }
    return 0;
}
