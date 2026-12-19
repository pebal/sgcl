//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/pdf417.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/pdf417_patterns.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    namespace pdf417 {
        int mixed_value(unsigned c) noexcept {
            if (c >= '0' && c <= '9') {
                return int(c - '0');
            }
            switch (c) {
                case '&': return 10;
                case '\r': return 11;
                case '\t': return 12;
                case ',': return 13;
                case ':': return 14;
                case '#': return 15;
                case '-': return 16;
                case '.': return 17;
                case '$': return 18;
                case '/': return 19;
                case '+': return 20;
                case '%': return 21;
                case '*': return 22;
                case '=': return 23;
                case '^': return 24;
                case ' ': return 26;
                default: return -1;
            }
        }

        int punct_value(unsigned c) noexcept {
            static constexpr char Table[] = ";<>@[\\]_`~!\r\t,:\n-.$/\"|*()?{}'";
            for (int i = 0; i < 29; ++i) {
                if (uint8_t(Table[i]) == c) {
                    return i;
                }
            }
            return -1;
        }

        void text(const std::vector<uint8_t>& d, size_t from, size_t to, int& sub, std::vector<unsigned>& out) {
            std::vector<unsigned> v;
            for (size_t i = from; i < to; ++i) {
                const unsigned c = d[i];
                const bool upper = (c >= 'A' && c <= 'Z') || c == ' ';
                const bool lower = (c >= 'a' && c <= 'z') || c == ' ';
                const int m = mixed_value(c), p = punct_value(c);
                switch (sub) {
                    case Alpha:
                        if (upper) {
                            v.push_back(c == ' ' ? 26 : c - 'A');
                        } else if (lower) {
                            v.push_back(27);   // ll
                            sub = Lower;
                            --i;
                        } else if (m >= 0) {
                            v.push_back(28);   // ml
                            sub = Mixed;
                            --i;
                        } else {
                            v.push_back(29);   // ps
                            v.push_back(unsigned(p));
                        }
                        break;
                    case Lower:
                        if (lower) {
                            v.push_back(c == ' ' ? 26 : c - 'a');
                        } else if (upper) {
                            v.push_back(27);   // as: one upper-case letter
                            v.push_back(c - 'A');
                        } else if (m >= 0) {
                            v.push_back(28);   // ml
                            sub = Mixed;
                            --i;
                        } else {
                            v.push_back(29);   // ps
                            v.push_back(unsigned(p));
                        }
                        break;
                    case Mixed:
                        if (m >= 0) {
                            v.push_back(unsigned(m));
                        } else if (upper) {
                            v.push_back(28);   // al
                            sub = Alpha;
                            --i;
                        } else if (lower) {
                            v.push_back(27);   // ll
                            sub = Lower;
                            --i;
                        } else if (i + 1 < to && punct_value(d[i + 1]) >= 0 && mixed_value(d[i + 1]) < 0) {
                            v.push_back(25);   // pl: a run of punctuation
                            sub = Punct;
                            --i;
                        } else {
                            v.push_back(29);   // ps
                            v.push_back(unsigned(p));
                        }
                        break;
                    default:   // Punct
                        if (p >= 0) {
                            v.push_back(unsigned(p));
                        } else {
                            v.push_back(29);   // al
                            sub = Alpha;
                            --i;
                        }
                        break;
                }
            }
            if (v.size() % 2) {
                v.push_back(29);   // the pad of an odd count
            }
            for (size_t i = 0; i < v.size(); i += 2) {
                out.push_back(30 * v[i] + v[i + 1]);
            }
        }

        void bytes(const std::vector<uint8_t>& d, size_t from, size_t to, std::vector<unsigned>& out) {
            size_t i = from;
            for (; to - i >= 6; i += 6) {
                uint64_t v = 0;
                for (size_t k = 0; k < 6; ++k) {
                    v = v << 8 | d[i + k];
                }
                unsigned g[5];
                for (int k = 4; k >= 0; --k) {
                    g[k] = unsigned(v % 900);
                    v /= 900;
                }
                out.insert(out.end(), g, g + 5);
            }
            for (; i < to; ++i) {
                out.push_back(d[i]);
            }
        }

        void digits(const std::vector<uint8_t>& d, size_t from, size_t to, std::vector<unsigned>& out) {
            for (size_t at = from; at < to;) {
                const size_t n = std::min<size_t>(44, to - at);
                std::vector<unsigned> dec(1, 1);   // the decimal digits, most significant first
                for (size_t k = 0; k < n; ++k) {
                    dec.push_back(d[at + k] - '0');
                }
                std::vector<unsigned> g;
                while (!(dec.size() == 1 && dec[0] == 0)) {
                    // dec /= 900, its remainder the next digit of base 900
                    std::vector<unsigned> q;
                    unsigned r = 0;
                    for (unsigned x : dec) {
                        r = r * 10 + x;
                        const unsigned y = r / 900;
                        r %= 900;
                        if (!q.empty() || y) {
                            q.push_back(y);
                        }
                    }
                    g.push_back(r);
                    dec = q.empty() ? std::vector<unsigned>(1, 0) : std::move(q);
                }
                out.insert(out.end(), g.rbegin(), g.rend());
                at += n;
            }
        }

        std::vector<unsigned> compact_data(const std::vector<uint8_t>& d) {
            std::vector<unsigned> out;
            enum { Text, Byte, Numeric } mode = Text;
            int sub = Alpha;
            const size_t n = d.size();
            auto digit_run = [&](size_t i) {
                size_t k = i;
                while (k < n && is_digit(d[k])) {
                    ++k;
                }
                return k - i;
            };
            // text characters from i up to a run of 13 digits
            auto text_run = [&](size_t i) {
                size_t k = i;
                while (k < n && is_text(d[k])) {
                    if (is_digit(d[k]) && digit_run(k) >= 13) {
                        break;
                    }
                    ++k;
                }
                return k - i;
            };
            size_t i = 0;
            while (i < n) {
                const size_t dr = digit_run(i);
                if (dr >= 13) {
                    out.push_back(NumericLatch);
                    mode = Numeric;
                    digits(d, i, i + dr, out);
                    i += dr;
                    continue;
                }
                const size_t tr = text_run(i);
                if (tr >= 5 || (tr > 0 && mode == Text)) {
                    if (mode != Text) {
                        out.push_back(TextLatch);
                        mode = Text;
                        sub = Alpha;
                    }
                    text(d, i, i + tr, sub, out);
                    i += tr;
                    continue;
                }
                // bytes up to a run of text of 5 or digits of 13
                size_t k = i;
                while (k < n) {
                    if (is_text(d[k]) && text_run(k) >= 5) {
                        break;
                    }
                    if (is_digit(d[k]) && digit_run(k) >= 13) {
                        break;
                    }
                    ++k;
                }
                // (a latch, not the shift of one byte: a shift after text padded
                // to a whole codeword would leave the pad's shift pending)
                k = std::max(k, i + 1);
                out.push_back((k - i) % 6 == 0 ? ByteLatch6 : ByteLatch);
                mode = Byte;
                bytes(d, i, k, out);
                i = k;
            }
            return out;
        }

        std::vector<unsigned> check(const std::vector<unsigned>& data, size_t k) {
            std::vector<unsigned> g(k + 1, 0);   // highest first, g[0] = 1
            g[0] = 1;
            unsigned root = 1;
            for (size_t j = 1; j <= k; ++j) {
                root = root * 3 % Prime;
                // g *= (x - root)
                for (size_t i = j; i > 0; --i) {
                    g[i] = (g[i] + Prime * Prime - g[i - 1] * root) % Prime;
                }
            }
            std::vector<unsigned> rem(k, 0);
            for (unsigned d : data) {
                const unsigned f = (d + (k ? rem[0] : 0)) % Prime;
                for (size_t j = 0; j + 1 < k; ++j) {
                    rem[j] = (rem[j + 1] + Prime * Prime - f * g[j + 1]) % Prime;
                }
                if (k) {
                    rem[k - 1] = (Prime * Prime - f * g[k]) % Prime;
                }
            }
            for (auto& r : rem) {
                r = (Prime - r) % Prime;
            }
            return rem;
        }
    }

    BarcodeSymbol pdf417_symbol(const std::vector<unsigned>& all, uint32_t rows, uint32_t cols, int level, bool compact) {
        using namespace pdf417;
        BarcodeSymbol sym;
        sym.kind = BarcodeKind::pdf417;
        sym.quiet = 2;
        sym.bar_height = 0;
        sym.width = 17 * (cols + 2) + (compact ? 1 : 35);
        constexpr uint32_t RowHeight = 3;
        sym.height = rows * RowHeight;
        sym.modules.reserve(size_t(sym.width) * sym.height);
        const unsigned e = unsigned(level);
        for (uint32_t i = 0; i < rows; ++i) {
            const size_t start = sym.modules.size();
            const unsigned cluster = i % 3, x = 30 * (i / 3);
            unsigned left, right;
            if (cluster == 0) {
                left = x + (rows - 1) / 3;
                right = x + (cols - 1);
            } else if (cluster == 1) {
                left = x + e * 3 + (rows - 1) % 3;
                right = x + (rows - 1) / 3;
            } else {
                left = x + (cols - 1);
                right = x + e * 3 + (rows - 1) % 3;
            }
            auto word = [&](unsigned v) {
                const uint32_t p = 0x10000u | Pdf417Patterns[cluster][v];
                for (int b = 16; b >= 0; --b) {
                    sym.modules.push_back(uint8_t((p >> b) & 1));
                }
            };
            sym.bars("81111113");
            word(left);
            for (uint32_t j = 0; j < cols; ++j) {
                word(all[size_t(i) * cols + j]);
            }
            if (compact) {
                sym.modules.push_back(1);
            } else {
                word(right);
                sym.bars("711311121");
            }
            // the row's height: the line repeated
            for (uint32_t r = 1; r < RowHeight; ++r) {
                for (size_t q = start; q < start + sym.width; ++q) {
                    sym.modules.push_back(sym.modules[q]);
                }
            }
        }
        return sym;
    }

    expected<BarcodeSymbol, error> pdf417_encode(const std::vector<uint8_t>& data, const Pdf417Options& o, std::string text) {
        using namespace pdf417;
        if (data.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        // at most 925 data codewords, and no byte takes less than 15/44 of
        // one (digits, 44 in 15 codewords): more bytes than 2720 never
        // fit, refused before they are compacted
        if (data.size() > 2720) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than a PDF417 symbol holds at its level (928 codewords)"));
        }
        std::vector<unsigned> words = compact_data(data);
        const size_t n = words.size() + 1;   // and the length descriptor
        int level = o.level >= 0 ? o.level : recommended_level(n);
        if (o.level < 0) {
            while (level > 0 && n + (size_t(2) << level) > 928) {
                --level;
            }
        }
        const size_t k = size_t(2) << level;
        const size_t m = n + k;
        if (m > 928) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than a PDF417 symbol holds at its level (928 codewords)"));
        }
        // the columns: as asked, or the symbol closest to three times as wide as tall
        uint32_t cols = 0, rows = 0;
        double best = 1e300;
        for (uint32_t c = o.columns ? o.columns : 1; c <= (o.columns ? o.columns : 30); ++c) {
            const uint32_t r = std::max<uint32_t>(3, uint32_t((m + c - 1) / c));
            if (r > 90 || size_t(r) * c > 928) {
                continue;
            }
            const double w = 17.0 * c + (o.compact ? 35 : 69), h = 3.0 * r;
            const double d = std::abs(w / h - 3.0);
            if (d < best) {
                best = d;
                cols = c;
                rows = r;
            }
        }
        if (!cols) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than a PDF417 symbol of these columns holds (90 rows)"));
        }
        const size_t slots = size_t(rows) * cols;
        std::vector<unsigned> all;
        all.reserve(slots);
        all.push_back(unsigned(slots - k));   // the length descriptor: itself, the data and the pads
        all.insert(all.end(), words.begin(), words.end());
        all.resize(slots - k, Pad);
        const std::vector<unsigned> ec = check(all, k);
        all.insert(all.end(), ec.begin(), ec.end());
        BarcodeSymbol sym = pdf417_symbol(all, rows, cols, level, o.compact);
        sym.text = std::move(text);
        sym.data = std::string(reinterpret_cast<const char*>(data.data()), data.size());
        return sym;
    }
}
