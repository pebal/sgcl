//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <src/codec/detail/gs1_ais.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The linear symbologies: Code 128 (ISO/IEC 15417) with GS1-128 (the GS1
// General Specifications), EAN-13, EAN-8, UPC-A and UPC-E (ISO/IEC 15420),
// Interleaved 2 of 5 (ISO/IEC 16390). Each made as a row of modules, 1 dark.
namespace sgcl::inline v1::codec::detail {
    // A symbol: its modules row after row (1 dark), what a reader shows of
    // it, the quiet zone and, for a linear one, the nominal bar height (in
    // modules)
    struct BarcodeSymbol {
        BarcodeKind kind = BarcodeKind::code128;
        uint32_t width = 0, height = 1;
        std::vector<uint8_t> modules;
        std::string text;
        uint32_t quiet = 10;
        uint32_t bar_height = 0;   // 0 for a 2D symbol
        std::string data;          // the bytes it carries (empty: the text's)
        bool gs1 = false;          // FNC1 first: GS1 element strings
        std::string add_on;        // an EAN/UPC add-on's digits

        SGCL_API void bars(const char* widths, bool dark_first = true);

        void pattern(const char* bits) {
            for (const char* p = bits; *p; ++p) {
                modules.push_back(uint8_t(*p == '1'));
            }
        }
    };

    inline error barcode_refused(const char* what) noexcept {
        return error(errc::invalid_argument, 0, string(what));
    }

    // The longest linear symbol of each symbology: what barcode::read reads
    // back, so that every symbol the library writes, drawn by to_image()
    // with its defaults and kept as PNG, reads back under the default
    // limits (RULES 7, DESIGN 1040; DESIGN 1009, round 1). One constant is
    // the writer's bound and its reader's cap (linear_decoder.cpp), so the
    // two cannot drift; CodecBarcodeBounds_Tests reads a symbol at each
    // bound back and refuses one past it. Each counts symbol characters,
    // not the text's: a shift, a code change, Code 39's and Code 93's full
    // ASCII pairs and the check characters take theirs. Past it the writer
    // answers errc::too_large, the message naming the bound: a text that
    // cannot fit at entry (Code 128: two digits a character at most), the
    // rest once the characters are counted, before any module. A reader
    // whose cap rose to 65 534 characters took 16-33 s and 0.6-1.5 GB a
    // failed read at scale 2: a longer symbol is a package of the readers'.
    //
    // Code 128: the symbol characters after the start, the check among
    // them (199 of data: 199 letters, 398 digits); the reader counts the
    // start with them and reads one more while it has fewer than 201
    inline constexpr size_t Code128MostValues = 200;
    // Code 39: the symbol characters between the start and the stop, the
    // check and full ASCII's pairs among them (100 letters, 50 characters
    // of full ASCII's pairs)
    inline constexpr size_t Code39MostSymbols = 100;
    // Code 93: the values after the start, its two checks and the shift
    // pairs among them (118 of data); the reader reads the stop at 120
    inline constexpr size_t Code93MostValues = 120;
    // Codabar: the symbol characters, its start and stop among them (99 of
    // data); the reader reads one more while it holds fewer than 101
    inline constexpr size_t CodabarMostSymbols = 101;
    // ITF: the digits (41 pairs); the reader reads a pair while it holds
    // 80 or fewer
    inline constexpr size_t ItfMostDigits = 82;

    inline error linear_too_large(const char* what) noexcept {
        return error(errc::too_large, 0, string(what));
    }

    // GS1-128's most data characters, the AIs and the FNC1 separators
    // counted, not the leading FNC1 (GS1 General Specifications 5.4.4.3)
    inline constexpr size_t Gs1_128MostCharacters = 48;

    inline error gs1_128_too_large() noexcept {
        return error(errc::too_large, 0, string("barcode: more than GS1-128's 48 data characters"));
    }

    // ---- Code 128 ----------------------------------------------------------

    // The 107 symbol characters (ISO/IEC 15417 Table 1): the widths of bar,
    // space, bar, space, bar, space in modules (11 a character; the stop
    // character's 13 with its final bar)
    inline constexpr const char* Code128Patterns[107] = {
        "212222", "222122", "222221", "121223", "121322", "131222", "122213", "122312", "132212", "221213", "221312", "231212", "112232",
        "122132", "122231", "113222", "123122", "123221", "223211", "221132", "221231", "213212", "223112", "312131", "311222", "321122",
        "321221", "312212", "322112", "322211", "212123", "212321", "232121", "111323", "131123", "131321", "112313", "132113", "132311",
        "211313", "231113", "231311", "112133", "112331", "132131", "113123", "113321", "133121", "313121", "211331", "231131", "213113",
        "213311", "213131", "311123", "311321", "331121", "312113", "312311", "332111", "314111", "221411", "431111", "111224", "111422",
        "121124", "121421", "141122", "141221", "112214", "112412", "122114", "122411", "142112", "142211", "241211", "221114", "413111",
        "241112", "134111", "111242", "121142", "121241", "114212", "124112", "124211", "411212", "421112", "421211", "212141", "214121",
        "412121", "111143", "111341", "131141", "114113", "114311", "411113", "411311", "113141", "114131", "311141", "411131", "211412",
        "211214", "211232", "2331112"};

    inline constexpr int Code128Fnc1 = 102, Code128Shift = 98, Code128ToC = 99, Code128StartA = 103, Code128Stop = 106;

    // An element of the data: a character 0..127, or FNC1 (-1)
    inline constexpr int Fnc1Element = -1;

    // The values of a message, the fewest symbol characters: a shortest
    // path over the elements with the code set A, B or C at each, a switch
    // costing one character, a shift (A to B or back, for one character)
    // one too; of paths as short, the one of fewest characters in A (B is
    // the set readers and other encoders take for text)
    SGCL_API std::vector<int> code128_values(const std::vector<int>& in);

    // The symbol of code128_values' values (the start, the check and the
    // stop among them), its modules at their exact count, 11 a value and 2
    // more for the stop's
    SGCL_API BarcodeSymbol code128_symbol(const std::vector<int>& values, BarcodeKind kind, std::string text);

    SGCL_API expected<BarcodeSymbol, error> code128_encode(std::string_view text);

    // The total length of an element string by the first two digits of its
    // AI, for the AIs of predefined length (GS1 General Specifications,
    // figure 5.10.1-1); 0 for a variable length, which ends with FNC1
    SGCL_API int gs1_predefined_length(const std::string& ai) noexcept;

    // The row of an AI of 2 to 4 digits in the table of the GS1 General
    // Specifications (src/codec/detail/gs1_ais.h), "3103" in "310n"'s;
    // null for an AI they do not assign
    SGCL_API const Gs1Ai* gs1_ai(std::string_view ai) noexcept;

    // "(AI)data(AI)data...": FNC1 first, each element string's AI and data,
    // FNC1 after each of a variable length but the last (the elements of
    // GS1-128, GS1 DataMatrix and DataBar Expanded alike). Written
    // strictly: an AI the specification assigns, its data of its format
    // (each part of its character set, N digits, X set 82, Y set 39, Z set
    // 64, and its length, fixed or at most), a decimal point within its
    // data, the check digit of 00, 01 and 02; errc::invalid_argument else.
    // Each caller bounds the text before it (GS1-128 80 characters, GS1
    // DataMatrix 5193, DataBar Expanded 125). A '(' in the data starts the
    // next element string: the text form holds no data with one
    SGCL_API expected<std::vector<int>, error> gs1_elements(std::string_view text);

    // The elements as a scanner sends them: the first FNC1 left out, the
    // others as GS
    SGCL_API std::string gs1_raw(const std::vector<int>& e);

    SGCL_API expected<BarcodeSymbol, error> gs1_128_encode(std::string_view text);

    // ---- EAN and UPC -------------------------------------------------------

    inline constexpr const char* EanL[10] = {"0001101", "0011001", "0010011", "0111101", "0100011", "0110001", "0101111", "0111011", "0110111", "0001011"};

    // The other two sets: R the complement of L, G R reversed
    SGCL_API std::string ean_digit(int d, char set);

    // The check digit of a GTIN's digits: from the right, weights 3, 1, 3...
    SGCL_API int gtin_check(const std::string& d) noexcept;

    // The digits with their check: `body` digits and one computed, or
    // body + 1 digits whose last is checked
    SGCL_API expected<std::string, error> with_check(std::string_view in, size_t body);

    inline constexpr const char* EanParity[10] = {"LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG", "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"};

    // EAN-13 of its 13 digits: the first in the parity of the six on the left
    SGCL_API BarcodeSymbol ean13_of(const std::string& d, BarcodeKind kind, std::string text);

    SGCL_API expected<BarcodeSymbol, error> ean13_encode(std::string_view in);

    SGCL_API expected<BarcodeSymbol, error> upca_encode(std::string_view in);

    SGCL_API expected<BarcodeSymbol, error> ean8_encode(std::string_view in);

    // UPC-E's six digits expanded to the UPC-A they stand for (number system ns)
    SGCL_API std::string upce_expand(char ns, const std::string& e);

    // The parities of UPC-E's six digits by the check digit, number system 0
    // (E even: set G, O odd: set L); number system 1 the opposite
    inline constexpr const char* UpceParity[10] = {"EEEOOO", "EEOEOO", "EEOOEO", "EEOOOE", "EOEEOO", "EOOEEO", "EOOOEE", "EOEOEO", "EOEOOE", "EOOEOE"};

    SGCL_API expected<BarcodeSymbol, error> upce_encode(std::string_view in);

    // ---- Interleaved 2 of 5 ------------------------------------------------

    inline constexpr const char* ItfDigits[10] = {"nnwwn", "wnnnw", "nwnnw", "wwnnn", "nnwnw", "wnwnn", "nwwnn", "nnnww", "wnnwn", "nwnwn"};

    SGCL_API expected<BarcodeSymbol, error> itf_encode(std::string_view in);
}
