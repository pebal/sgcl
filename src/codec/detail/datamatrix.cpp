//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/datamatrix.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/gf_rs.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    std::vector<unsigned> datamatrix_ascii(const std::string& data) {
        std::vector<unsigned> cw;
        for (size_t i = 0; i < data.size();) {
            const unsigned char c = uint8_t(data[i]);
            if (c >= '0' && c <= '9' && i + 1 < data.size() && data[i + 1] >= '0' && data[i + 1] <= '9') {
                cw.push_back(130 + unsigned(c - '0') * 10 + unsigned(data[i + 1] - '0'));
                i += 2;
            } else if (c < 128) {
                cw.push_back(unsigned(c) + 1);
                ++i;
            } else {
                cw.push_back(235);
                cw.push_back(unsigned(c) - 127);
                ++i;
            }
        }
        return cw;
    }

    DataMatrixPlacement::DataMatrixPlacement(int nrow, int ncol)
    : _nrow(nrow), _ncol(ncol), _at(size_t(nrow) * size_t(ncol), 0) {
        int chr = 1, row = 4, col = 0;
        do {
            if (row == nrow && col == 0) {
                _corner1(chr++);
            }
            if (row == nrow - 2 && col == 0 && ncol % 4) {
                _corner2(chr++);
            }
            if (row == nrow - 2 && col == 0 && ncol % 8 == 4) {
                _corner3(chr++);
            }
            if (row == nrow + 4 && col == 2 && ncol % 8 == 0) {
                _corner4(chr++);
            }
            // up and to the right
            do {
                if (row < nrow && col >= 0 && !_at[size_t(row) * ncol + size_t(col)]) {
                    _utah(row, col, chr++);
                }
                row -= 2;
                col += 2;
            } while (row >= 0 && col < ncol);
            row += 1;
            col += 3;
            // down and to the left
            do {
                if (row >= 0 && col < ncol && !_at[size_t(row) * ncol + size_t(col)]) {
                    _utah(row, col, chr++);
                }
                row += 2;
                col -= 2;
            } while (row < nrow && col >= 0);
            row += 3;
            col += 1;
        } while (row < nrow || col < ncol);
        // a corner the order leaves: its fixed pattern, two dark modules
        if (!_at[size_t(nrow) * ncol - 1]) {
            _at[size_t(nrow) * ncol - 1] = Dark;
            _at[size_t(nrow - 2) * ncol + size_t(ncol - 2)] = Dark;
        }
    }

    bool DataMatrixPlacement::dark(int row, int col, const std::vector<unsigned>& cw) const noexcept {
        const uint32_t v = _at[size_t(row) * _ncol + size_t(col)];
        if (v == Dark) {
            return true;
        }
        if (v == 0) {
            return false;
        }
        const uint32_t chr = v >> 3, bit = (v & 7) + 1;
        return chr >= 1 && chr <= cw.size() && ((cw[chr - 1] >> (8 - bit)) & 1);
    }

    void DataMatrixPlacement::_module(int row, int col, int chr, int bit) noexcept {
        if (row < 0) {
            row += _nrow;
            col += 4 - ((_nrow + 4) % 8);
        }
        if (col < 0) {
            col += _ncol;
            row += 4 - ((_ncol + 4) % 8);
        }
        // the wraps of Annex F keep the square and rectangular sizes inside
        // the matrix; in DMRE's 26 x 40 and 26 x 48 (a matrix of 24 rows and
        // 36 or 44 columns, which no corner pattern starts) the last columns'
        // wrap carries five bits of codewords 23 and 45 down past the bottom
        // row: they continue at the top, the five modules the order leaves
        // there (zint's symbols of every DMRE size, module for module:
        // CodecBarcodeZint.DataMatrixEverySizeSameModules)
        if (row >= _nrow) {
            row -= _nrow;
        }
        if (row < 0 || col < 0 || row >= _nrow || col >= _ncol) {
            return;
        }
        _at[size_t(row) * _ncol + size_t(col)] = uint32_t(chr) << 3 | uint32_t(bit - 1);
    }

    void DataMatrixPlacement::_utah(int row, int col, int chr) noexcept {
        _module(row - 2, col - 2, chr, 1);
        _module(row - 2, col - 1, chr, 2);
        _module(row - 1, col - 2, chr, 3);
        _module(row - 1, col - 1, chr, 4);
        _module(row - 1, col, chr, 5);
        _module(row, col - 2, chr, 6);
        _module(row, col - 1, chr, 7);
        _module(row, col, chr, 8);
    }

    void DataMatrixPlacement::_corner1(int chr) noexcept {
        _module(_nrow - 1, 0, chr, 1);
        _module(_nrow - 1, 1, chr, 2);
        _module(_nrow - 1, 2, chr, 3);
        _module(0, _ncol - 2, chr, 4);
        _module(0, _ncol - 1, chr, 5);
        _module(1, _ncol - 1, chr, 6);
        _module(2, _ncol - 1, chr, 7);
        _module(3, _ncol - 1, chr, 8);
    }

    void DataMatrixPlacement::_corner2(int chr) noexcept {
        _module(_nrow - 3, 0, chr, 1);
        _module(_nrow - 2, 0, chr, 2);
        _module(_nrow - 1, 0, chr, 3);
        _module(0, _ncol - 4, chr, 4);
        _module(0, _ncol - 3, chr, 5);
        _module(0, _ncol - 2, chr, 6);
        _module(0, _ncol - 1, chr, 7);
        _module(1, _ncol - 1, chr, 8);
    }

    void DataMatrixPlacement::_corner3(int chr) noexcept {
        _module(_nrow - 3, 0, chr, 1);
        _module(_nrow - 2, 0, chr, 2);
        _module(_nrow - 1, 0, chr, 3);
        _module(0, _ncol - 2, chr, 4);
        _module(0, _ncol - 1, chr, 5);
        _module(1, _ncol - 1, chr, 6);
        _module(2, _ncol - 1, chr, 7);
        _module(3, _ncol - 1, chr, 8);
    }

    void DataMatrixPlacement::_corner4(int chr) noexcept {
        _module(_nrow - 1, 0, chr, 1);
        _module(_nrow - 1, _ncol - 1, chr, 2);
        _module(0, _ncol - 3, chr, 3);
        _module(0, _ncol - 2, chr, 4);
        _module(0, _ncol - 1, chr, 5);
        _module(1, _ncol - 3, chr, 6);
        _module(1, _ncol - 2, chr, 7);
        _module(1, _ncol - 1, chr, 8);
    }

    std::vector<unsigned> datamatrix_codewords(std::vector<unsigned> data, const DataMatrixSize& z) {
        if (data.size() < z.data) {
            data.push_back(129);
        }
        while (data.size() < z.data) {
            const unsigned position = unsigned(data.size()) + 1;
            unsigned pad = 129 + ((149 * position) % 253) + 1;
            if (pad > 254) {
                pad -= 254;
            }
            data.push_back(pad);
        }
        const GaloisField gf(8, 0x12D);
        const size_t blocks = z.blocks, ecc_each = z.ecc / blocks;
        std::vector<unsigned> out(size_t(z.data) + z.ecc);
        for (size_t b = 0; b < blocks; ++b) {
            std::vector<unsigned> part;
            for (size_t i = b; i < z.data; i += blocks) {
                part.push_back(data[i]);
            }
            const std::vector<unsigned> check = gf.check(part, ecc_each);
            for (size_t i = 0; i < part.size(); ++i) {
                out[b + i * blocks] = part[i];
            }
            for (size_t i = 0; i < ecc_each; ++i) {
                out[datamatrix_check_at(z, b, i)] = check[i];
            }
        }
        return out;
    }

    const DataMatrixSize* datamatrix_size(unsigned rows, unsigned cols) noexcept {
        for (const auto& z : DataMatrixSizes) {
            if (z.rows == rows && z.cols == cols) {
                return &z;
            }
        }
        for (const auto& z : DataMatrixRectSizes) {
            if (z.rows == rows && z.cols == cols) {
                return &z;
            }
        }
        for (const auto& z : DataMatrixDmreSizes) {
            if (z.rows == rows && z.cols == cols) {
                return &z;
            }
        }
        return nullptr;
    }

    BarcodeSymbol datamatrix_symbol(const std::vector<unsigned>& all, const DataMatrixSize& z) {
        const int nrow = z.region_rows * z.regions_down, ncol = z.region_cols * z.regions_across;
        const DataMatrixPlacement place(nrow, ncol);
        BarcodeSymbol s;
        s.kind = BarcodeKind::datamatrix;
        s.width = z.cols;
        s.height = z.rows;
        s.modules.assign(size_t(s.width) * s.height, 0);
        const unsigned rh = z.region_rows + 2u, rw = z.region_cols + 2u;
        for (unsigned y = 0; y < s.height; ++y) {
            for (unsigned x = 0; x < s.width; ++x) {
                const unsigned ry = y % rh, rx = x % rw;
                bool d;
                if (rx == 0 || ry == rh - 1) {
                    d = true;   // the solid L: left and bottom
                } else if (ry == 0) {
                    d = rx % 2 == 0;   // the clock track above
                } else if (rx == rw - 1) {
                    d = ry % 2 == 1;   // and on the right
                } else {
                    const int r = int((y / rh) * z.region_rows + ry - 1), c = int((x / rw) * z.region_cols + rx - 1);
                    d = place.dark(r, c, all);
                }
                s.modules[size_t(y) * s.width + x] = uint8_t(d);
            }
        }
        s.quiet = 1;
        return s;
    }

    std::vector<unsigned> datamatrix_gs1_ascii(const std::vector<int>& elements) {
        std::vector<unsigned> cw;
        for (size_t i = 0; i < elements.size();) {
            const int c = elements[i];
            if (c == Fnc1Element) {
                cw.push_back(232);
                ++i;
            } else if (c >= '0' && c <= '9' && i + 1 < elements.size() && elements[i + 1] >= '0' && elements[i + 1] <= '9') {
                cw.push_back(130 + unsigned(c - '0') * 10 + unsigned(elements[i + 1] - '0'));
                i += 2;
            } else {
                cw.push_back(unsigned(c) + 1);
                ++i;
            }
        }
        return cw;
    }

    expected<BarcodeSymbol, error> datamatrix_of(const std::vector<unsigned>& cw) {
        const DataMatrixSize* z = nullptr;
        for (const auto& s : DataMatrixSizes) {
            if (s.data >= cw.size()) {
                z = &s;
                break;
            }
        }
        if (!z) {
            return unexpected(datamatrix_too_large());
        }
        return datamatrix_symbol(datamatrix_codewords(cw, *z), *z);
    }

    expected<BarcodeSymbol, error> datamatrix_encode(const std::string& data) {
        if (data.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        if (data.size() > DataMatrixMostBytes) {
            return unexpected(datamatrix_too_large());
        }
        auto made = datamatrix_of(datamatrix_ascii(data));
        if (!made) {
            return made;
        }
        made->text = data;
        made->data = data;
        return made;
    }

    expected<BarcodeSymbol, error> datamatrix_gs1_encode(std::string_view text) {
        if (text.size() > DataMatrixGs1MostText) {
            return unexpected(datamatrix_too_large());
        }
        auto elements = gs1_elements(text);
        if (!elements) {
            return unexpected(elements.error());
        }
        auto made = datamatrix_of(datamatrix_gs1_ascii(*elements));
        if (!made) {
            return made;
        }
        made->text = std::string(text);
        made->data = gs1_raw(*elements);
        made->gs1 = true;
        return made;
    }
}
