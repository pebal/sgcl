//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::line_editor: the keys of a terminal in, the line out, over streams in
// memory (what an SSH channel gives it) and on a pseudo-terminal (the
// program's own terminal, in a child started on it); the screen it draws
// checked where it says something (the scroll, the cursor's column).
// Audit io-slog 14: the controls of a history entry, of a completion and of
// the line drawn escaped, never raw; a paste without an end held bounded.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <src/io/detail/columns.h>   // the column widths read (the library's, DESIGN 571)

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using sgcl::string_view;
    using sgcl::vector;

    // The lines a run of keys makes, each as [text], nullopt as <end>, ^C
    // as <interrupted>, until the input ends
    std::string lines_of(const std::string& keys, io::line_editor_options o = {}, int columns = 80, io::buffer* screen = nullptr) {
        io::buffer in;
        (void)in.write(string(keys));
        io::buffer out;
        io::line_editor ed(in, out, columns, o);
        std::string got;
        for (int i = 0; i < 100; ++i) {
            auto r = ed.read_line("> ");
            if (!r) {
                if (r.error().is_interrupted()) {
                    got += "<interrupted>";
                    continue;
                }
                got += "<error " + std::string(r.error().message().as_string_view()) + ">";
                break;
            }
            if (!*r) {
                got += "<end>";
                break;
            }
            got += "[" + std::string((*r)->as_string_view()) + "]";
        }
        if (screen) {
            (void)screen->write(out.text());
        }
        return got;
    }

    // The keys of a terminal
    const std::string Left = "\x1b[D", Right = "\x1b[C", Up = "\x1b[A", Down = "\x1b[B";
    const std::string Home = "\x1b[H", End = "\x1b[F", Delete = "\x1b[3~";
    const std::string CtrlLeft = "\x1b[1;5D", CtrlRight = "\x1b[1;5C";
    const std::string PasteStart = "\x1b[200~", PasteEnd = "\x1b[201~";
}

TEST(IoLineEditor_Tests, PlainLines) {
    EXPECT_EQ(lines_of("hello\rworld\n"), "[hello][world]<end>");
    EXPECT_EQ(lines_of(""), "<end>");
    EXPECT_EQ(lines_of("\r\r"), "[][]<end>");
    EXPECT_EQ(lines_of("unfinished"), "<end>");   // the input ended inside a line: no line
}

TEST(IoLineEditor_Tests, TheCursorMoves) {
    EXPECT_EQ(lines_of("ac" + Left + "b\r"), "[abc]<end>");
    EXPECT_EQ(lines_of("bc" + Home + "a" + End + "d\r"), "[abcd]<end>");
    EXPECT_EQ(lines_of("bc\x01" "a\x05" "d\r"), "[abcd]<end>");   // ^A ^E
    EXPECT_EQ(lines_of("ac\x02" "b\x06" "d\r"), "[abcd]<end>");   // ^B ^F
    EXPECT_EQ(lines_of("x" + Left + Left + Left + "y" + Right + Right + Right + "z\r"), "[yxz]<end>");   // stops at the ends
    EXPECT_EQ(lines_of("bc\x1bOH" "a\x1bOF" "d\r"), "[abcd]<end>");   // the application keypad's Home and End
    EXPECT_EQ(lines_of("bc\x1b[1~" "a\x1b[4~" "d\r"), "[abcd]<end>");
}

TEST(IoLineEditor_Tests, Words) {
    EXPECT_EQ(lines_of("one two three" + CtrlLeft + "X\r"), "[one two Xthree]<end>");
    EXPECT_EQ(lines_of("one two three" + CtrlLeft + CtrlLeft + "X\r"), "[one Xtwo three]<end>");
    EXPECT_EQ(lines_of("one two" + Home + CtrlRight + "X\r"), "[oneX two]<end>");
    EXPECT_EQ(lines_of("one two\x1b" "bX\r"), "[one Xtwo]<end>");   // Alt-B
    EXPECT_EQ(lines_of("one two" + Home + "\x1b" "fX\r"), "[oneX two]<end>");   // Alt-F
    EXPECT_EQ(lines_of("one two three\x17\r"), "[one two ]<end>");   // ^W
    EXPECT_EQ(lines_of("one two   \x17\r"), "[one ]<end>");
    EXPECT_EQ(lines_of("one two" + Home + "\x1b" "d\r"), "[ two]<end>");   // Alt-D
    EXPECT_EQ(lines_of("one two\x1b\x7f\r"), "[one ]<end>");   // Alt-Backspace
}

TEST(IoLineEditor_Tests, Deleting) {
    EXPECT_EQ(lines_of("abc\x7f\r"), "[ab]<end>");
    EXPECT_EQ(lines_of("abc\b\b\r"), "[a]<end>");
    EXPECT_EQ(lines_of("\x7f\x7f" "a\r"), "[a]<end>");
    EXPECT_EQ(lines_of("abc" + Home + Delete + "\r"), "[bc]<end>");
    EXPECT_EQ(lines_of("abc" + Home + "\x04\r"), "[bc]<end>");   // ^D on a line that is not empty
    EXPECT_EQ(lines_of("abc" + Delete + "\r"), "[abc]<end>");
    EXPECT_EQ(lines_of("abcdef" + Left + Left + "\x0b\r"), "[abcd]<end>");   // ^K
    EXPECT_EQ(lines_of("abcdef" + Left + Left + "\x15\r"), "[ef]<end>");   // ^U
    EXPECT_EQ(lines_of("abcdef" + Left + Left + "\x0b" + Home + "\x19\r"), "[efabcd]<end>");   // ^Y
    EXPECT_EQ(lines_of("ab\x14\r"), "[ba]<end>");   // ^T at the end
    EXPECT_EQ(lines_of("abc" + Left + "\x14\r"), "[acb]<end>");
    EXPECT_EQ(lines_of("a\x14\r"), "[a]<end>");
}

TEST(IoLineEditor_Tests, EndAndInterrupt) {
    EXPECT_EQ(lines_of("\x04" "never\r"), "<end>");
    EXPECT_EQ(lines_of("abc\x03" "next\r"), "<interrupted>[next]<end>");
}

TEST(IoLineEditor_Tests, History) {
    EXPECT_EQ(lines_of("one\rtwo\r" + Up + "\r" + Up + Up + "\r"), "[one][two][two][one]<end>");
    EXPECT_EQ(lines_of("one\rtwo\r" + Up + Up + Up + Up + "\r"), "[one][two][one]<end>");   // stops at the oldest
    EXPECT_EQ(lines_of("one\rdraft" + Up + Down + "\r"), "[one][draft]<end>");   // the line being written comes back
    EXPECT_EQ(lines_of("one\r" + Down + "x\r"), "[one][x]<end>");
    EXPECT_EQ(lines_of("one\r\x10\r"), "[one][one]<end>");   // ^P
    EXPECT_EQ(lines_of("a\rb\r\x10\x10\x0e\r"), "[a][b][b]<end>");   // ^N
    EXPECT_EQ(lines_of(Up + "x\r"), "[x]<end>");   // nothing to go back to
}

TEST(IoLineEditor_Tests, TheHistoryKept) {
    io::buffer in;
    (void)in.write(string("one\rone\r\rtwo\r"));
    io::buffer out;
    io::line_editor ed(in, out, 80, {.history_size = 2});
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(ed.read_line());
    }
    // the same line twice once, an empty one never
    ASSERT_EQ(ed.history().size(), 2u);
    EXPECT_EQ(ed.history()[0], "one");
    EXPECT_EQ(ed.history()[1], "two");
    ed.add_history("three");
    ed.add_history("three");
    ed.add_history("");
    ASSERT_EQ(ed.history().size(), 2u);   // the oldest dropped at the size
    EXPECT_EQ(ed.history()[0], "two");
    EXPECT_EQ(ed.history()[1], "three");
    ed.clear_history();
    EXPECT_TRUE(ed.history().empty());
}

// A history entry has the line's limit, 65 536 characters (counted as the
// editor decodes them: a two-byte character one, a byte that begins none
// one): an entry of the limit is taken and Up recalls it whole, one more is
// refused with std::invalid_argument and the history stays as it was; an
// empty entry is left out, as before. Before, add_history took any entry and
// Up made it the line past the limit (65 537 characters read back). A
// completion that would make the line longer than the limit is refused with
// a bell, as a key is, the line unchanged; before, it made the line of
// 70 001 characters that read_line returned
TEST(IoLineEditor_Tests, AHistoryEntryHasTheLinesLimit) {
    constexpr size_t Most = 65536;
    // the entry added, then Up and Enter: the line read back
    auto recalled = [](const std::string& entry, bool& threw) {
        io::buffer in;
        (void)in.write(string(Up + "\r"));
        io::buffer out;
        io::line_editor ed(in, out);
        ed.add_history("before");
        threw = false;
        try {
            ed.add_history(string(entry));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        EXPECT_EQ(ed.history().size(), threw ? 1u : 2u);
        auto r = ed.read_line();
        return r && *r ? std::string((*r)->as_string_view()) : std::string("<none>");
    };
    auto repeated = [](std::string_view unit, size_t n) {
        std::string out;
        for (size_t i = 0; i < n; ++i) {
            out += unit;
        }
        return out;
    };
    bool threw = false;
    const std::string at_most = repeated("h", Most);
    EXPECT_EQ(recalled(at_most, threw), at_most);   // the limit: taken and recalled whole
    EXPECT_FALSE(threw);
    const std::string past = repeated("h", Most + 1);
    const std::string got = recalled(past, threw);
    EXPECT_TRUE(threw);
    EXPECT_LE(got.size(), Most) << "an entry of " << past.size() << " characters recalled as a line of " << got.size();
    EXPECT_EQ(got, "before");   // the refused entry not kept: Up finds the one before it
    // characters, not bytes: 65 536 two-byte characters are taken, one more is not
    const std::string wide = repeated("\xc3\xa9", Most);
    EXPECT_EQ(recalled(wide, threw), wide);
    EXPECT_FALSE(threw);
    (void)recalled(repeated("\xc3\xa9", Most + 1), threw);
    EXPECT_TRUE(threw);
    // a byte that begins no character is one, U+FFFD, as the line has it
    EXPECT_EQ(recalled(repeated("\xff", Most), threw), repeated("\xef\xbf\xbd", Most));
    EXPECT_FALSE(threw);
    (void)recalled(repeated("\xff", Most + 1), threw);
    EXPECT_TRUE(threw);
    // an empty entry is left out, no exception
    io::buffer in;
    io::buffer out;
    io::line_editor ed(in, out);
    EXPECT_NO_THROW(ed.add_history(""));
    EXPECT_TRUE(ed.history().empty());

    // a completion past the limit: a bell, the line as typed
    io::line_editor_options o;
    o.complete = [](string_view, size_t) {
        return vector<string>{string(std::string(70000, 'c'))};
    };
    io::buffer screen;
    EXPECT_EQ(lines_of("c\t\r", o, 80, &screen), "[c]<end>");
    EXPECT_NE(std::string(screen.text().as_string_view()).find('\a'), std::string::npos);
    // within it, the candidate taken whole: the line of the limit exactly
    o.complete = [](string_view, size_t) {
        return vector<string>{string(std::string(Most, 'c'))};
    };
    EXPECT_EQ(lines_of("c\t\r", o), "[" + std::string(Most, 'c') + "]<end>");
}

TEST(IoLineEditor_Tests, Completion) {
    io::line_editor_options o;
    o.complete = [](string_view line, size_t cursor) {
        const std::string_view before = line.substr(0, cursor);
        vector<string> out;
        for (const char* c : {"help", "hello", "history", "quit"}) {
            if (std::string_view(c).substr(0, before.size()) == before) {
                out.push_back(string(c));
            }
        }
        return out;
    };
    EXPECT_EQ(lines_of("q\t\r", o), "[quit]<end>");
    EXPECT_EQ(lines_of("he\t\r", o), "[hel]<end>");   // the common beginning
    EXPECT_EQ(lines_of("hel\tp\r", o), "[help]<end>");
    EXPECT_EQ(lines_of("x\t\r", o), "[x]<end>");   // nothing: a bell
    // the text after the cursor stays
    EXPECT_EQ(lines_of("q --now\x01\x06\t\r", o), "[quit --now]<end>");
    // a second Tab lists them
    io::buffer screen;
    EXPECT_EQ(lines_of("h\t\t\r", o, 80, &screen), "[h]<end>");
    EXPECT_NE(std::string(screen.text().as_string_view()).find("help  hello  history\r\n"), std::string::npos);
    // no function: a Tab is nothing
    EXPECT_EQ(lines_of("a\tb\r"), "[ab]<end>");
}

// The completion is given the whole line and the cursor's byte in it: a
// slice without an owner of the UTF-8 the editor keeps beside the line
// through every edit (DESIGN 594; before it, DESIGN 587: a copy of the line
// made at the first Tab after each change)
TEST(IoLineEditor_Tests, CompletionSeesTheLineAndTheCursorsByte) {
    struct Seen {
        std::string line;
        size_t cursor;
    };
    std::vector<Seen> seen;   // plain data: what the callback was given
    io::line_editor_options o;
    o.complete = [&seen](string_view line, size_t cursor) {
        seen.push_back({std::string(line), cursor});   // a string_view for the call: no managed copy
        return vector<string>();
    };
    // Tabs and moves, then a key that changes the line
    EXPECT_EQ(lines_of("z\xc3\xa9" "b c\t" + Left + "\t" + Left + "\t\tx\t\r", o), "[z\xc3\xa9" "bx c]<end>");
    ASSERT_EQ(seen.size(), 5u);
    EXPECT_EQ(seen[0].line, "z\xc3\xa9" "b c");
    EXPECT_EQ(seen[0].cursor, 6u);
    EXPECT_EQ(seen[1].cursor, 5u);
    EXPECT_EQ(seen[2].cursor, 4u);   // after "zéb": the two bytes of "é" counted
    EXPECT_EQ(seen[3].cursor, 4u);
    EXPECT_EQ(seen[4].line, "z\xc3\xa9" "bx c");
    EXPECT_EQ(seen[4].cursor, 5u);
}

namespace {
    // What a completion that finds nothing was given at each Tab of the
    // keys, as "line|cursor"
    std::string tabs_of(const std::string& keys, const std::vector<std::string>& history = {}) {
        std::string got;
        io::line_editor_options o;
        o.complete = [&got](string_view line, size_t cursor) {
            got += "[" + std::string(line) + "|" + std::to_string(cursor) + "]";
            return vector<string>();
        };
        io::buffer in;
        (void)in.write(string(keys));
        io::buffer out;
        io::line_editor ed(in, out, 80, o);
        for (const std::string& h : history) {
            ed.add_history(string(h));
        }
        (void)ed.read_line("> ");
        return got;
    }
}

// The line and the cursor's byte after each kind of edit, the expected
// values written by hand from the keys (the bytes: "é" 2, "日" 3, "😀" 4)
TEST(IoLineEditor_Tests, CompletionAfterEachEdit) {
    EXPECT_EQ(tabs_of("\t\r"), "[|0]");   // the empty line
    EXPECT_EQ(tabs_of("ab\x01\t\x05\t\r"), "[ab|0][ab|2]");   // the cursor at the start and at the end
    // characters of 2, 3 and 4 bytes, the cursor moved over each
    EXPECT_EQ(tabs_of("\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80\t" + Left + "\t" + Left + "\t" + Left + "\t" + Right + Right + "\t\r"),
              "[\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80|9][\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80|5]"
              "[\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80|2][\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80|0]"
              "[\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80|5]");
    // Backspace and Delete of a 3-byte character
    EXPECT_EQ(tabs_of("a\xe6\x97\xa5" "b\x7f\x7f\t\r"), "[a|1]");
    EXPECT_EQ(tabs_of("a\xe6\x97\xa5" "b" + Left + Left + Delete + "\t\r"), "[ab|1]");
    // ^K, ^U, ^W, Alt-D and ^Y
    EXPECT_EQ(tabs_of("one \xc3\xa9two" + Left + Left + "\x0b\t\r"), "[one \xc3\xa9t|7]");
    EXPECT_EQ(tabs_of("one \xc3\xa9two" + Left + Left + "\x15\t\r"), "[wo|0]");
    EXPECT_EQ(tabs_of("one \xc3\xa9two\x17\t\x19\x19\t\r"), "[one |4][one \xc3\xa9two\xc3\xa9two|14]");
    EXPECT_EQ(tabs_of("one \xc3\xa9two\x01\x1b" "d\t\r"), "[ \xc3\xa9two|0]");
    // ^T over characters of different lengths, in the middle and at the end
    EXPECT_EQ(tabs_of("a\xe6\x97\xa5" "b" + Left + "\x14\t\r"), "[ab\xe6\x97\xa5|5]");
    EXPECT_EQ(tabs_of("a\xe6\x97\xa5" "\x14\t\r"), "[\xe6\x97\xa5" "a|4]");
    // a history entry recalled, and the draft brought back below it
    EXPECT_EQ(tabs_of("dr\xc3\xa9" + Up + "\t" + Down + "\t\r", {"h\xc3\xa9llo"}), "[h\xc3\xa9llo|6][dr\xc3\xa9|4]");
    // a paste, its broken byte the editor's U+FFFD (3 bytes)
    EXPECT_EQ(tabs_of("ab" + Left + PasteStart + "x\xff\xc3\xa9" + PasteEnd + "\t\r"), "[ax\xef\xbf\xbd\xc3\xa9" "b|7]");
    // a completion taken: the text before the cursor replaced, the rest kept
    io::line_editor_options o;
    std::string got;
    o.complete = [&got](string_view line, size_t cursor) {
        got += "[" + std::string(line) + "|" + std::to_string(cursor) + "]";
        vector<string> out;
        out.push_back(string("h\xc3\xa9llo"));
        return out;
    };
    EXPECT_EQ(lines_of("h --x" + Left + Left + Left + Left + "\t\t\r", o), "[h\xc3\xa9llo --x]<end>");
    EXPECT_EQ(got, "[h --x|1][h\xc3\xa9llo --x|6]");
}

// Long lines, where the editor writes and measures UTF-8 16 characters at a
// time (NEON): runs of ASCII of every length from 0 to 40 between characters
// of 2, 3 and 4 bytes, pasted, recalled from the history, cut and yanked
// twice; valid UTF-8 comes back as it went in (the editor's U+FFFD is only
// for bytes that are none), so the expected line is the text itself
TEST(IoLineEditor_Tests, CompletionOnLongLines) {
    std::string text;
    const char* const wide[] = {"\xc3\xa9", "\xe6\x97\xa5", "\xf0\x9f\x98\x80"};
    for (int run = 0; run <= 40; ++run) {
        for (int k = 0; k < run; ++k) {
            text += char('a' + (run + k) % 26);
        }
        text += wide[run % 3];
    }
    text += std::string(100, 'z');   // the line ending in ASCII rounds
    const std::string n = std::to_string(text.size());
    EXPECT_EQ(tabs_of(PasteStart + text + PasteEnd + "\t" + Home + "\t\r"), "[" + text + "|" + n + "][" + text + "|0]");
    EXPECT_EQ(tabs_of("x" + Up + "\t" + Left + "\t\r", {text}), "[" + text + "|" + n + "][" + text + "|" + std::to_string(text.size() - 1) + "]");
    EXPECT_EQ(tabs_of(PasteStart + text + PasteEnd + "\x15\t\x19\x19\t\r"), "[|0][" + text + text + "|" + std::to_string(2 * text.size()) + "]");
    // a word moved over from the end, the text (no space in it): its bytes counted back from the cursor
    EXPECT_EQ(tabs_of(PasteStart + text + " " + text + PasteEnd + CtrlLeft + "\t\r"),
              "[" + text + " " + text + "|" + std::to_string(text.size() + 1) + "]");
}

namespace {
    // n characters typed, then n times "x" and a Tab at the end of the
    // line: each Tab follows a change of the line (DESIGN 587 point 4, 594)
    std::string typed_then_x_tab(size_t n) {
        std::string keys(n, 'a');
        for (size_t i = 0; i < n; ++i) {
            keys += "x\t";
        }
        return keys;
    }

    // The keys fed to the editing machine with a completion that finds
    // nothing; the Tabs it was given
    size_t feed_with_completion(const std::string& keys) {
        size_t tabs = 0;
        io::line_editor_options o;
        o.complete = [&tabs](const auto&, size_t) {
            ++tabs;
            return vector<string>();
        };
        io::detail::LineEditing editing("> ", 80, nullptr, &o.complete, &o.width);
        std::string screen = editing.start();
        for (unsigned char b : keys) {
            screen.clear();
            editing.feed(b, screen);
        }
        memory_linearity::keep(screen.data());
        return tabs;
    }
}

// The bytes a unit of "x" + Tab costs, the line growing (the line's own two
// characters a unit): the line in UTF-32 (8 bytes a unit) and the UTF-8
// buffer kept beside it for the completion (2 bytes), each grown by
// doubling: held at most ~3x (the old block and the new one while it
// grows), 30 bytes, allocated at most ~2x of the final capacity, which is
// at most 2x the size, 40 bytes; the bounds 48 and 64 leave the
// allocator's size classes room; measured (Release, macOS) 19.6 bytes of
// peak and 29.4 allocated a unit, x4.30 for 4n. The old code made a string
// of the whole line at every Tab after a change: O(line) bytes a unit,
// quadratic in all (measured on it: 22 478 bytes allocated a unit, x16.03
// for 4n). Unmanaged memory, which Release counts (the managed copy the
// old code made beside it only in Debug)
TEST(IoLineEditor_Tests, MemoryTabAfterEachKeyLinear) {
    EXPECT_MEMORY_LINEAR(typed_then_x_tab, feed_with_completion,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 48, .allocated_per_unit = 64,
                                                   .which = memory_linearity::memory::unmanaged});
}

// A Tab after a change of the line allocates nothing of the library's: the
// completion is given a view of the line the editor keeps
TEST(IoLineEditor_Tests, ATabAfterAChangeAllocatesNothing) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "unmanaged memory not counted in this program";
    }
    size_t tabs = 0;
    io::line_editor_options o;
    o.complete = [&tabs](const auto&, size_t) {
        ++tabs;
        return vector<string>();
    };
    io::detail::LineEditing editing("> ", 80, nullptr, &o.complete, &o.width);
    std::string screen = editing.start();
    screen.reserve(4096);
    for (int i = 0; i < 20000; ++i) {
        screen.clear();
        editing.feed('a', screen);
    }
    for (int i = 0; i < 100; ++i) {
        screen.clear();
        editing.feed(i % 2 ? 'x' : 0x7F, screen);   // a change: a character typed or deleted
        screen.clear();
        memory_meter m;
        editing.feed('\t', screen);
        m.stop();
        EXPECT_EQ(m.unmanaged().allocated_bytes, 0u) << "Tab " << i << ": " << m.describe();
    }
    EXPECT_EQ(tabs, 100u);
}

TEST(IoLineEditor_Tests, Utf8) {
    EXPECT_EQ(lines_of("zażółć\r"), "[zażółć]<end>");
    EXPECT_EQ(lines_of("aé" + Left + "x\r"), "[axé]<end>");   // a character, not a byte, at a time
    EXPECT_EQ(lines_of("日本語\x7f\r"), "[日本]<end>");
    EXPECT_EQ(lines_of("a😀b" + Left + Left + "\x7f\r"), "[😀b]<end>");
    EXPECT_EQ(lines_of("a\xff" "b\r"), "[a\xef\xbf\xbd" "b]<end>");   // a byte of no character: U+FFFD
    // a sequence broken by a key: U+FFFD, and the key is a key (found by the fuzzer: a control drawn raw)
    io::buffer screen;
    EXPECT_EQ(lines_of("abc\xda\x1b[Dz\r", {}, 80, &screen), "[abcz\xef\xbf\xbd]<end>");
    for (unsigned char c : std::string(screen.text().as_string_view())) {
        EXPECT_TRUE(c >= 0x20 || c == 0x1b || c == '\r' || c == '\n');
    }
}

TEST(IoLineEditor_Tests, BracketedPaste) {
    // pasted text is text: its ESC, ^C, Tab are not keys
    EXPECT_EQ(lines_of(PasteStart + "a\x03" "b\tc" + PasteEnd + "\r"), "[ab\tc]<end>");
    // a line end in a paste ends a line, the rest is the next one's
    EXPECT_EQ(lines_of(PasteStart + "one\ntwo\nthree" + PasteEnd + "!\r"), "[one][two][three!]<end>");
    // what looks like the end and is not
    EXPECT_EQ(lines_of(PasteStart + "a\x1b[20x" + PasteEnd + "\r"), "[a[20x]<end>");
    EXPECT_EQ(lines_of(PasteStart + "é" + PasteEnd + Left + "x\r"), "[xé]<end>");
}

TEST(IoLineEditor_Tests, TheScreen) {
    io::buffer screen;
    lines_of("ab" + Left + "\r", {}, 80, &screen);
    std::string s(screen.text().as_string_view());
    EXPECT_EQ(s.substr(0, 8), "\x1b[?2004h");   // bracketed paste asked for
    EXPECT_NE(s.find("\r> ab\x1b[K\r\x1b[3C"), std::string::npos) << s;   // the cursor on the b
    EXPECT_NE(s.find("\x1b[?2004l"), std::string::npos);
}

TEST(IoLineEditor_Tests, AWideLineScrolls) {
    io::buffer screen;
    lines_of(std::string(30, 'x') + "END\r", {}, 20, &screen);
    std::string s(screen.text().as_string_view());
    // 20 columns: the prompt and 17 of the line, the end of it in view
    EXPECT_NE(s.find("\r> " + std::string(14, 'x') + "END\x1b[K\r\x1b[19C"), std::string::npos) << s;
    io::buffer back;
    lines_of(std::string(30, 'x') + Home + "\r", {}, 20, &back);
    std::string b(back.text().as_string_view());
    EXPECT_NE(b.find("\r> " + std::string(17, 'x') + "\x1b[K\r\x1b[2C"), std::string::npos) << b;
}

TEST(IoLineEditor_Tests, ALineHasALimit) {
    // a cut yanked again and again doubles the line (found by the fuzzer): past 65536 characters a key that adds is a bell
    std::string keys = "abcdefgh";
    for (int i = 0; i < 20; ++i) {
        keys += "\x17\x19\x19";   // ^W the whole line, ^Y twice
    }
    keys += "\r";
    io::buffer screen;
    std::string got = lines_of(keys, {}, 80, &screen);
    EXPECT_LE(got.size(), size_t(65536 + 16));
    EXPECT_GE(got.size(), size_t(32768));
    EXPECT_NE(std::string(screen.text().as_string_view()).find('\a'), std::string::npos);
}

TEST(IoLineEditor_Tests, TheColumnsOfWideCharacters) {
    using io::detail::char_columns;
    EXPECT_EQ(char_columns(U'a'), 1);
    EXPECT_EQ(char_columns(U'é'), 1);
    EXPECT_EQ(char_columns(U'́'), 0);   // a combining acute
    EXPECT_EQ(char_columns(U'‍'), 0);   // ZWJ
    EXPECT_EQ(char_columns(U'️'), 0);
    EXPECT_EQ(char_columns(U'日'), 2);
    EXPECT_EQ(char_columns(U'한'), 2);
    EXPECT_EQ(char_columns(U'Ａ'), 2);   // fullwidth
    EXPECT_EQ(char_columns(U'😀'), 2);
    EXPECT_EQ(char_columns(U'\U00020000'), 2);
    io::buffer screen;
    lines_of("日本\r", {}, 80, &screen);
    EXPECT_NE(std::string(screen.text().as_string_view()).find("\r> 日本\x1b[K\r\x1b[6C"), std::string::npos);
    // the program's own table
    io::line_editor_options o;
    o.width = [](char32_t) { return 3; };
    io::buffer own;
    lines_of("ab\r", o, 80, &own);
    EXPECT_NE(std::string(own.text().as_string_view()).find("\r> ab\x1b[K\r\x1b[12C"), std::string::npos);   // the prompt's too
}

// A key's refresh costs the room, not the line (the stage close's fuzz
// pass, 2026-11-01: the line_editor harness timed out at 6 s on 300 000
// keys). The view walks back from the cursor and draws until the room's
// columns are used; a character of no width (a combining mark) uses none,
// so a line of them was walked and drawn whole at every key. Counted by the
// program's width function, called once for each character the refresh
// looks at, and by the bytes drawn: a key after a paste of N combining
// marks and one after 4N cost the same, the view's most (4 characters a
// column of the room) walked back from the cursor at the end and drawn
// without being measured again: 307 calls and 625 bytes a key at 80
// columns for both. Before: 48 004 calls and 32 012 bytes a key for
// N = 16 000, 192 004 and 128 012 for 4N
TEST(IoLineEditor_Tests, AKeyCostsTheRoomNotTheLine) {
    struct Cost {
        size_t calls = 0;
        size_t bytes = 0;
    };
    const int columns = 80;
    const size_t room = size_t(columns) - 2 - 1;   // the prompt "> " and the cursor's column
    auto per_key = [&](const std::string& pasted) {
        size_t calls = 0;
        vector<string> history;
        function<vector<string>(string_view, size_t)> complete;
        function<int(char32_t)> width = [&calls](char32_t c) {
            ++calls;
            return io::detail::char_columns(c);
        };
        io::detail::LineEditing editing("> ", columns, &history, &complete, &width);
        std::string screen = editing.start();
        for (unsigned char b : "a" + PasteStart + pasted + PasteEnd) {
            editing.feed(b, screen);
        }
        constexpr size_t Keys = 200;
        calls = 0;
        size_t bytes = 0;
        for (size_t k = 0; k < Keys; ++k) {
            for (unsigned char b : std::string_view("x\x7f")) {   // a character and a Backspace: two refreshes
                screen.clear();
                editing.feed(b, screen);
                bytes += screen.size();
            }
        }
        return Cost{calls / (2 * Keys), bytes / (2 * Keys)};
    };
    std::string marks;
    for (int i = 0; i < 16000; ++i) {
        marks += "\xcc\x81";   // U+0301, a combining acute: no columns
    }
    const Cost n = per_key(marks);
    const Cost four = per_key(marks + marks + marks + marks);
    std::printf("a key after 16000 marks: %zu calls, %zu bytes; after 64000: %zu calls, %zu bytes\n", n.calls, n.bytes,
                four.calls, four.bytes);
    EXPECT_EQ(n.calls, four.calls);
    EXPECT_EQ(n.bytes, four.bytes);
    EXPECT_LE(n.calls, 4 * room);                  // the walk back, at most the view's characters; nothing after the cursor
    EXPECT_LE(n.bytes, 4 * room * 2 + 32);         // two bytes a mark, the prompt and the editor's sequences
    // text whose marks fit its columns is drawn whole: 30 letters with an
    // acute each, 60 characters in 30 columns
    std::string accented;
    for (int i = 0; i < 30; ++i) {
        accented += "e\xcc\x81";
    }
    io::buffer screen;
    EXPECT_EQ(lines_of(accented + "\r", {}, columns, &screen), "[" + accented + "]<end>");
    EXPECT_NE(std::string(screen.text().as_string_view()).find("\r> " + accented + "\x1b[K\r\x1b[32C"), std::string::npos);
}

TEST(IoLineEditor_Tests, APromptInColour) {
    io::buffer in;
    (void)in.write(string("x\r"));
    io::buffer out;
    io::line_editor ed(in, out);
    ASSERT_TRUE(ed.read_line("\x1b[32m$\x1b[0m "));
    EXPECT_NE(std::string(out.text().as_string_view()).find("x\x1b[K\r\x1b[3C"), std::string::npos);   // the prompt two columns
}

TEST(IoLineEditor_Tests, ClearScreen) {
    io::buffer screen;
    EXPECT_EQ(lines_of("ab\x0c" "c\r", {}, 80, &screen), "[abc]<end>");
    EXPECT_NE(std::string(screen.text().as_string_view()).find("\x1b[H\x1b[2J"), std::string::npos);
}

TEST(IoLineEditor_Tests, ATaskReads) {
    auto t = []() -> async::task<std::string> {
        io::buffer in;
        (void)in.write(string("abc" + Left + "X\rsecond\r"));
        io::buffer out;
        io::line_editor ed(in, out);
        std::string got;
        for (;;) {
            auto r = co_await ed.async_read_line("? ");
            if (!r || !*r) {
                break;
            }
            got += "[" + std::string((*r)->as_string_view()) + "]";
        }
        co_return got;
    };
    EXPECT_EQ(async::spawn(t()).wait(), "[abXc][second]");
}

TEST(IoLineEditor_Tests, AFailingStream) {
    auto failing = [](sgcl::span<sgcl::byte>) -> sgcl::expected<size_t, io::error> {
        return sgcl::unexpected(io::error(std::make_error_code(std::errc::connection_reset), "read"));
    };
    io::buffer out;
    io::line_editor ed(std::move(failing), out);   // a callable, copied into a managed object of its own
    auto r = ed.read_line();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::connection_reset);
}

TEST(IoLineEditor_Tests, OnTheProgramsTerminal) {
    // this program again, on a pseudo-terminal, reading two lines from its
    // own terminal in raw mode and printing them
    if (std::getenv("SGCL_LINE_EDITOR_CHILD")) {
        io::line_editor ed;
        for (int i = 0; i < 2; ++i) {
            auto r = ed.read_line("in> ");
            if (!r || !*r) {
                break;
            }
            (void)io::stdout.write(string("got:" + std::string((*r)->as_string_view()) + "\r\n"));
        }
        return;
    }
    io::pty p = io::open_pty().value();
    io::command c(io::executable().value(), "--gtest_filter=IoLineEditor_Tests.OnTheProgramsTerminal");
    auto env = io::environ();
    env.push_back({"SGCL_LINE_EDITOR_CHILD", "1"});
    c.env = env;
    ASSERT_TRUE(p.start(c));
    std::string seen;
    auto wait_for = [&](const std::string& what) {
        for (int i = 0; i < 2000 && seen.find(what) == std::string::npos; ++i) {
            sgcl::byte b[256];
            auto n = p.read(sgcl::span<sgcl::byte>(b, sizeof b));
            if (!n || *n == 0) {
                break;
            }
            seen.append(reinterpret_cast<const char*>(b), *n);
        }
    };
    wait_for("in> ");
    ASSERT_TRUE(p.write(string("ac" + Left + "b\r")));
    wait_for("got:abc");
    wait_for("in> ");
    ASSERT_TRUE(p.write(string("x" + Up + "\r")));
    wait_for("got:abc\r\n");
    (void)io::read_all(p);
    EXPECT_TRUE(c.wait());
    EXPECT_NE(seen.find("got:abc"), std::string::npos) << seen;
    EXPECT_EQ(seen.find("got:x"), std::string::npos) << seen;
}

TEST(IoLineEditor_Tests, AStandardInputThatIsNoTerminal) {
    io::command c(io::executable().value(), "--gtest_filter=IoLineEditor_Tests.OnTheProgramsTerminal");
    auto env = io::environ();
    env.push_back({"SGCL_LINE_EDITOR_CHILD", "1"});
    c.env = env;
    io::buffer in;
    (void)in.write(string("plain line\r\nsecond\n"));
    c.in = in;
    auto out = c.output();
    ASSERT_TRUE(out) << out.error().message();
    EXPECT_NE(std::string(out->as_string_view()).find("in> got:plain line\r\nin> got:second\r\n"), std::string::npos) << std::string(out->as_string_view());
}


namespace {
    // Whether every ESC of a screen starts one of the editor's own
    // sequences: ESC [, parameters of digits, ';' or '?', and the final
    // of a sequence the editor writes (K, C, H, J, h, l); and whether no C1
    // control (U+0080..U+009F, 0xC2 0x80..0x9F in UTF-8) is in it
    bool only_the_editors_own(const std::string& s) {
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) >= 0x80 && static_cast<unsigned char>(s[i + 1]) <= 0x9F) {
                return false;
            }
            if (c == 0x07) {
                return false;   // no bell is rung in these runs: a BEL is the input's
            }
            if (c != 0x1b) {
                continue;
            }
            if (i + 1 >= s.size() || s[i + 1] != '[') {
                return false;
            }
            size_t k = i + 2;
            while (k < s.size() && ((s[k] >= '0' && s[k] <= '9') || s[k] == ';' || s[k] == '?')) {
                ++k;
            }
            if (k >= s.size() || std::string_view("KCHJhl").find(s[k]) == std::string_view::npos) {
                return false;
            }
        }
        return true;
    }
}

// A history entry with an OSC (set the title) and a C1 CSI: drawn as \xHH,
// the line read keeps its bytes, the cursor counts the escapes' columns
TEST(IoLineEditor_Tests, TheControlsOfTheHistoryEscaped) {
    io::buffer in;
    (void)in.write(string(Up + "\r" + Up + Up + "\r" + Up + "\r"));
    io::buffer out;
    io::line_editor ed(in, out, 80);
    ed.add_history(string("a\x1b]0;x\x07"));
    ed.add_history(string("b\xc2\x9b" "2J"));
    auto first = ed.read_line("> ");
    ASSERT_TRUE(first);
    ASSERT_TRUE(*first);
    EXPECT_EQ(std::string((*first)->as_string_view()), "b\xc2\x9b" "2J");   // the line as it was
    auto second = ed.read_line("> ");
    ASSERT_TRUE(second);
    ASSERT_TRUE(*second);
    EXPECT_EQ(std::string((*second)->as_string_view()), "a\x1b]0;x\x07");
    std::string screen(out.text().as_string_view());
    EXPECT_TRUE(only_the_editors_own(screen)) << screen;
    EXPECT_NE(screen.find("\r> a\\x1B]0;x\\x07\x1b[K\r\x1b[15C"), std::string::npos) << screen;   // 2 + 1 + 4 + 4 + 4 columns
    EXPECT_NE(screen.find("\r> b\\xC2\\x9B2J\x1b[K"), std::string::npos) << screen;
}

// Typed: a C1 control in UTF-8 and a right-to-left override, kept in the
// line, drawn escaped; a completion's candidates listed escaped
TEST(IoLineEditor_Tests, TheControlsOfTheLineAndOfCompletionsEscaped) {
    io::buffer screen;
    EXPECT_EQ(lines_of("x\xc2\x9by\xe2\x80\xaez\r", {}, 80, &screen), "[x\xc2\x9by\xe2\x80\xaez]<end>");
    std::string s(screen.text().as_string_view());
    EXPECT_TRUE(only_the_editors_own(s)) << s;
    EXPECT_EQ(s.find("\xe2\x80\xae"), std::string::npos) << s;
    EXPECT_NE(s.find("x\\xC2\\x9By\\xE2\\x80\\xAEz"), std::string::npos) << s;
    io::line_editor_options o;
    o.complete = [](string_view, size_t) {
        vector<string> out;
        out.push_back(string("go\x1b[2J"));
        out.push_back(string("gx\x1b]52;c;eA==\x07"));
        return out;
    };
    io::buffer listed;
    EXPECT_EQ(lines_of("g\t\t\r", o, 80, &listed), "[g]<end>");   // no common beginning past "g": a bell, then the list
    std::string l(listed.text().as_string_view());
    EXPECT_EQ(l.find("\x1b]52"), std::string::npos) << l;
    EXPECT_EQ(l.find("\x1b[2J"), std::string::npos) << l;
    EXPECT_NE(l.find("go\\x1B[2J  gx\\x1B]52;c;eA==\\x07\r\n"), std::string::npos) << l;
}

// A paste that never ends (an SSH client sending ESC [ 200 ~ and then
// 10 MB): the bytes held stay at the longest line's, the rest dropped with
// one bell; a paste within the bound is text as before
TEST(IoLineEditor_Tests, APasteWithoutAnEndIsBounded) {
    vector<string> history;
    function<vector<string>(string_view, size_t)> complete;
    function<int(char32_t)> width;
    io::detail::LineEditing editing("> ", 80, &history, &complete, &width);
    std::string screen = editing.start();
    for (unsigned char b : std::string_view("\x1b[200~")) {
        editing.feed(b, screen);
    }
    screen.clear();
    for (size_t i = 0; i < (size_t(10) << 20); ++i) {
        editing.feed('a', screen);
    }
    EXPECT_LE(editing.paste_held(), size_t(1) << 18);
    EXPECT_EQ(std::count(screen.begin(), screen.end(), '\a'), 1);
    for (unsigned char b : std::string_view("\x1b[201~")) {
        editing.feed(b, screen);
    }
    EXPECT_EQ(editing.paste_held(), 0u);
    EXPECT_EQ(editing.line(), "");   // past the longest line: refused whole, as before
    EXPECT_EQ(lines_of(PasteStart + std::string(1000, 'b') + PasteEnd + "\r"), "[" + std::string(1000, 'b') + "]<end>");
    // the bytes of end markers that are none count too (final review of
    // P27: "\x1b[201x" again and again grew the paste past the bound)
    io::detail::LineEditing again("> ", 80, &history, &complete, &width);
    std::string drawn = again.start();
    for (unsigned char b : std::string_view("\x1b[200~")) {
        again.feed(b, drawn);
    }
    drawn.clear();
    for (size_t i = 0; i < (size_t(2) << 20); ++i) {
        for (unsigned char b : std::string_view("\x1b[201x")) {
            again.feed(b, drawn);
        }
        if ((i & 0xFFFF) == 0) {
            drawn.clear();
        }
    }
    EXPECT_LE(again.paste_held(), size_t(1) << 18);
    for (unsigned char b : std::string_view("\x1b[201\x1b[201\x1b[201")) {
        again.feed(b, drawn);
    }
    EXPECT_LE(again.paste_held(), size_t(1) << 18);
}

#endif
