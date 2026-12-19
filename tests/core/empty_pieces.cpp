//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An empty piece has no owner (DESIGN 1025): every operation of slice and
// string that returns a piece of its object (subslice, first, last, substr,
// as_slice(pos, n), the trims, trim_prefix, trim_suffix, the pieces of split)
// returns the empty slice without an owner when nothing is left, so that an
// empty piece keeps nothing alive, and a slice of the same owner otherwise.
// Every element type: int and byte for the element operations, the five
// character types for the text ones. The pieces are made in a frame of their
// own and read after a forced collection.
#include <tests/types.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {
    template<class P>
    void expect_empty_without_owner(const P& p) {
        EXPECT_TRUE(p.empty());
        EXPECT_FALSE(p.owner());
        EXPECT_EQ(p.data(), nullptr);
    }

    template<class P, class Q>
    void expect_same_owner(const P& p, const Q& of, size_t size) {
        EXPECT_EQ(p.size(), size);
        ASSERT_TRUE(p.owner());
        EXPECT_EQ(p.owner().get(), of.owner().get());
    }

    template<class T>
    void elements_of_a_slice() {
        vector<T> v;
        for (int i = 0; i < 4; ++i) {
            v.push_back(T(i + 1));
        }
        const slice<const T> s = v;
        slice<const T> empty[5];
        slice<const T> kept[5];
        off_frame([&] {
            empty[0] = s.subslice(4);
            empty[1] = s.subslice(1, 0);
            empty[2] = s.subspan(2, 0);
            empty[3] = s.first(0);
            empty[4] = s.last(0);
            kept[0] = s.subslice(1);
            kept[1] = s.subslice(1, 2);
            kept[2] = s.subspan(0, 3);
            kept[3] = s.first(1);
            kept[4] = s.last(2);
        });
        collector::clear_stack();
        collector::force_collect(true);
        for (const auto& p : empty) {
            expect_empty_without_owner(p);
        }
        const size_t sizes[5] = {3, 2, 3, 1, 2};
        for (int i = 0; i < 5; ++i) {
            expect_same_owner(kept[i], s, sizes[i]);
        }
        EXPECT_EQ(kept[4][0], T(3));
        // a piece of an empty piece: empty, no owner
        expect_empty_without_owner(empty[0].subslice(0));
        expect_empty_without_owner(empty[0].first(0));
    }

    template<class CharT>
    basic_string<CharT> text_of(std::string_view ascii) {
        std::basic_string<CharT> t;
        for (char c : ascii) {
            t.push_back(CharT(c));
        }
        return basic_string<CharT>(t);
    }

    template<class CharT>
    std::basic_string_view<CharT> view_of(const basic_string<CharT>& t) {
        return std::basic_string_view<CharT>(t.data(), t.size());
    }

    // The text operations of a slice: all-space text trims to nothing, a word
    // in spaces keeps the word, both of the same owner
    template<class CharT>
    void text_of_a_slice() {
        const basic_string<CharT> spaces = text_of<CharT>("    ");
        const basic_string<CharT> word_text = text_of<CharT>("  ab  ");
        const basic_string<CharT> space = text_of<CharT>(" ");
        const slice<const CharT> s = spaces;
        const slice<const CharT> w = word_text;
        const auto sv = view_of(spaces);
        const auto wv = view_of(word_text);
        const auto spv = view_of(space);
        slice<const CharT> empty[12];
        slice<const CharT> kept[11];
        off_frame([&] {
            empty[0] = s.trim();
            empty[1] = s.trim_left();
            empty[2] = s.trim_right();
            empty[3] = s.trim(spv);
            empty[4] = s.trim_left(spv);
            empty[5] = s.trim_right(spv);
            empty[6] = s.trim_prefix(sv);
            empty[7] = s.trim_suffix(sv);
            empty[8] = s.substr(4);
            empty[9] = s.substr(1, 0);
            empty[10] = w.trim_prefix(wv);
            empty[11] = s.trim(U" ");
            kept[0] = w.trim();
            kept[1] = w.trim_left();
            kept[2] = w.trim_right();
            kept[3] = w.trim(spv);
            kept[4] = w.trim_left(spv);
            kept[5] = w.trim_right(spv);
            kept[6] = w.trim_prefix(spv);
            kept[7] = w.trim_suffix(spv);
            kept[8] = w.substr(2, 2);
            kept[9] = w.substr(0);
            kept[10] = w.trim_right(U" ");   // a set of code points; for char32_t the characters themselves
        });
        collector::clear_stack();
        collector::force_collect(true);
        for (const auto& p : empty) {
            expect_empty_without_owner(p);
        }
        const size_t sizes[11] = {2, 4, 4, 2, 4, 4, 5, 5, 2, 6, 4};
        for (int i = 0; i < 11; ++i) {
            expect_same_owner(kept[i], w, sizes[i]);
        }
        EXPECT_EQ(kept[0][0], CharT('a'));
        EXPECT_EQ(kept[0][1], CharT('b'));
    }

    // The same operations of a string, and as_slice(pos, n) and the pieces
    // of split
    template<class CharT>
    void pieces_of_a_string() {
        const basic_string<CharT> spaces = text_of<CharT>("    ");
        const basic_string<CharT> w = text_of<CharT>("  ab  ");
        const basic_string<CharT> list = text_of<CharT>("a,,b,");
        const basic_string<CharT> space = text_of<CharT>(" ");
        const auto sv = view_of(spaces);
        const auto spv = view_of(space);
        const slice<const CharT> whole = w.as_slice();
        const slice<const CharT> whole_list = list.as_slice();
        slice<const CharT> empty[13];
        slice<const CharT> kept[10];
        slice<const CharT> split[4];
        int pieces = 0;
        off_frame([&] {
            empty[0] = spaces.trim();
            empty[1] = spaces.trim_left();
            empty[2] = spaces.trim_right();
            empty[3] = spaces.trim(spv);
            empty[4] = spaces.trim_left(spv);
            empty[5] = spaces.trim_right(spv);
            empty[6] = spaces.trim_prefix(sv);
            empty[7] = spaces.trim_suffix(sv);
            empty[8] = w.substr(6);
            empty[9] = w.substr(1, 0);
            empty[10] = w.as_slice(6);
            empty[11] = w.as_slice(2, 0);
            empty[12] = spaces.trim(U" ");
            kept[0] = w.trim();
            kept[1] = w.trim_left();
            kept[2] = w.trim_right();
            kept[3] = w.trim(spv);
            kept[4] = w.trim_prefix(spv);
            kept[5] = w.trim_suffix(spv);
            kept[6] = w.substr(2, 2);
            kept[7] = w.as_slice(1);
            kept[8] = w.as_slice(2, 3);
            kept[9] = w.substr();
            for (slice<const CharT> p : list.split(CharT(','))) {
                if (pieces < 4) {
                    split[pieces] = p;
                }
                ++pieces;
            }
        });
        collector::clear_stack();
        collector::force_collect(true);
        for (const auto& p : empty) {
            expect_empty_without_owner(p);
        }
        const size_t sizes[10] = {2, 4, 4, 2, 5, 5, 2, 5, 3, 6};
        for (int i = 0; i < 10; ++i) {
            expect_same_owner(kept[i], whole, sizes[i]);
        }
        // "a,,b," splits into a, (empty), b, (empty)
        ASSERT_EQ(pieces, 4);
        expect_same_owner(split[0], whole_list, 1);
        expect_empty_without_owner(split[1]);
        expect_same_owner(split[2], whole_list, 1);
        expect_empty_without_owner(split[3]);
        EXPECT_EQ(split[2][0], CharT('b'));
    }
}

TEST(EmptyPieces_Tests, ElementsOfASliceOfInt) {
    elements_of_a_slice<int>();
}

TEST(EmptyPieces_Tests, ElementsOfASliceOfBytes) {
    elements_of_a_slice<std::byte>();
}

TEST(EmptyPieces_Tests, ElementsOfASliceOfEveryCharacterType) {
    elements_of_a_slice<char>();
    elements_of_a_slice<wchar_t>();
    elements_of_a_slice<char8_t>();
    elements_of_a_slice<char16_t>();
    elements_of_a_slice<char32_t>();
}

TEST(EmptyPieces_Tests, TextOfASliceOfEveryCharacterType) {
    text_of_a_slice<char>();
    text_of_a_slice<wchar_t>();
    text_of_a_slice<char8_t>();
    text_of_a_slice<char16_t>();
    text_of_a_slice<char32_t>();
}

TEST(EmptyPieces_Tests, PiecesOfAStringOfEveryCharacterType) {
    pieces_of_a_string<char>();
    pieces_of_a_string<wchar_t>();
    pieces_of_a_string<char8_t>();
    pieces_of_a_string<char16_t>();
    pieces_of_a_string<char32_t>();
}

TEST(EmptyPieces_Tests, AnEmptyPieceKeepsNothingAlive) {
    // a slice's empty piece kept the whole object alive (a string's did not:
    // two behaviours); now the string's object goes once the string lets go,
    // whichever made the piece
    weak_ptr<const void> watch;
    string_slice piece;
    string_slice trimmed;
    off_frame([&] {
        string text = "               a long text of its own object             ";
        watch = weak_ptr<const void>(text.as_slice().owner());
        const string_slice whole = text;
        piece = whole.subslice(3, 0);
        trimmed = whole.as_slice().trim(" abcdefghijklmnopqrstuvwxyz");
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_TRUE(piece.empty());
    EXPECT_TRUE(trimmed.empty());
    EXPECT_TRUE(watch.expired());
}
