//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What a reader found of one symbol, whatever the symbology: its data in
// pieces of one interpretation each, GS1 or not, its structured append, its
// corners in the image; and how a reading of a whole image went.
namespace sgcl::inline v1::codec::detail {
    struct ScanFound {
        std::vector<ScanPiece> pieces;
        bool gs1 = false;
        bool has_part = false;
        uint32_t part_index = 0, part_count = 0;
        std::string part_id;
        ScanPoint corners[4];
        std::string shown;        // the text, where the symbology says what it shows (the linear ones)
        bool has_shown = false;

        // Bytes under the ECI in force, joined to the last piece when it is
        // under the same one (a character's bytes may straddle segments)
        SGCL_API void add(std::string_view bytes, int eci);

        std::string data() const {
            return eci_bytes(pieces);
        }

        // UTF-8; GS1 element strings in parentheses where they parse
        SGCL_API std::string text() const;

        ScanPoint centre() const noexcept {
            return (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25;
        }

        double size() const noexcept {
            return (scan_distance(corners[0], corners[2]) + scan_distance(corners[1], corners[3])) * 0.5;
        }
    };

    // A barcode read: the symbol as written (rebuilt by its writer) and what
    // was found of it
    struct BarcodeRead {
        BarcodeSymbol symbol;
        ScanFound found;
    };

    // How the reading of an image went, beside what it found: whether a
    // symbol was located but not corrected (checksum), or valid in a mode
    // the module does not read yet (unsupported)
    struct ScanStatus {
        bool damaged = false;
        bool unsupported = false;
    };

    // Whether a symbol at `c` of size `s` lies on one already found (a
    // symbol found twice: by two finder triples, two scan lines, two
    // passes): the results not yet in the budget's grid of symbols found go
    // into it, then the grid is asked (ScanSeen: a few cells a question, not
    // every symbol found); the cells and symbols looked at are charged to
    // the budget. A symbol a quarter the size of this one or less is
    // another symbol
    template<class T>
    bool scan_seen(const std::vector<T>& found, ScanPoint c, double s, ScanBudget& budget) {
        ScanSeen& seen = budget.seen;
        for (; seen.synced < found.size(); ++seen.synced) {
            const ScanFound& f = found[seen.synced].found;
            const ScanPoint fc = f.centre();
            seen.add(fc.x, fc.y, f.size());
        }
        uint64_t work = 1;
        const bool near = seen.near(c.x, c.y, s, work);
        (void)budget.spend(work);   // a few units: a refusal stops the readers after this symbol
        return near;
    }

    // Reading order: by the centre, top to bottom in rows (a row begins at
    // the highest symbol left and takes those whose centres lie within half
    // the median size below it: a fixed band's edge would part two symbols
    // side by side), each row left to right
    template<class T>
    void scan_reading_order(std::vector<T>& found) {
        if (found.size() < 2) {
            return;
        }
        std::vector<double> sizes;
        for (const auto& f : found) {
            sizes.push_back(f.found.size());
        }
        std::nth_element(sizes.begin(), sizes.begin() + ptrdiff_t(sizes.size() / 2), sizes.end());
        const double reach = std::max(1.0, sizes[sizes.size() / 2]) / 2;
        std::stable_sort(found.begin(), found.end(), [](const T& a, const T& b) { return a.found.centre().y < b.found.centre().y; });
        for (size_t start = 0; start < found.size();) {
            const double top = found[start].found.centre().y;
            size_t end = start + 1;
            while (end < found.size() && found[end].found.centre().y - top <= reach) {
                ++end;
            }
            std::stable_sort(found.begin() + ptrdiff_t(start), found.begin() + ptrdiff_t(end),
                             [](const T& a, const T& b) { return a.found.centre().x < b.found.centre().x; });
            start = end;
        }
    }

    // The one nearest the image's centre first
    template<class T>
    void scan_centre_first(std::vector<T>& found, double width, double height) {
        const ScanPoint c{width / 2, height / 2};
        std::stable_sort(found.begin(), found.end(),
                         [&](const T& a, const T& b) { return scan_distance(a.found.centre(), c) < scan_distance(b.found.centre(), c); });
    }

    // A pattern's centre found again on each row that crosses it (a finder,
    // a bullseye), merged into one: the running mean of its places and
    // module sizes, and how many rows found it
    // (16 bytes: an image of candidates everywhere, a checkerboard's, holds
    // one for every few pixels)
    struct ScanCentre {
        float x = 0, y = 0, module = 0;
        int count = 1;
    };

    // The centres of one bit matrix: each detection merged into a centre
    // closer than `reach` of its modules in x and in y, of a module within a
    // factor of two, or added. The centres are kept in grids, one for each
    // class of module sizes (a power of two), of cells of at least `reach`
    // modules of the class; a detection looks in its class and the two
    // beside it, a few cells round it each, so that merging costs a bounded
    // number of cells, never the number of centres found before (an image
    // of tiny finder patterns has hundreds of thousands of them)
    class ScanCentres {
    public:
        ScanCentres(uint32_t width, uint32_t height, double reach) noexcept
        : _width(width), _height(height), _reach(reach) {
        }

        SGCL_API void add(double x, double y, double module);

        std::vector<ScanCentre> centres;

    private:
        static constexpr int Classes = 32;

        struct Grid {
            double cell = 0;
            uint32_t cols = 0, rows = 0;
            std::vector<uint32_t> head;   // a cell's first centre + 1, 0 for none
        };

        // Modules below 1 pixel class 0, [1, 2) class 1, [2, 4) class 2 …
        static int _class_of(double module) noexcept {
            return module < 1 ? 0 : std::min(Classes - 1, int(std::ilogb(module)) + 1);
        }

        // A class's grid, made at its first use: cells of `reach` modules of
        // the class's largest, 8 pixels at least
        SGCL_API Grid& _grid(int k);

        uint32_t _width, _height;
        double _reach;
        Grid _grids[Classes];
        std::vector<uint32_t> _next;   // a centre's next in its cell + 1
    };

    // A bit stream read most significant first
    class ScanBitReader {
    public:
        ScanBitReader(const std::vector<uint8_t>& bytes) noexcept
        : _bytes(bytes) {
        }

        SGCL_INLINE_HOT size_t left() const noexcept {
            return _bytes.size() * 8 - _at;
        }

        // n bits (n <= 32), or false past the end
        SGCL_API bool read(int n, uint32_t& v) noexcept;

    private:
        const std::vector<uint8_t>& _bytes;
        size_t _at = 0;
    };
}
