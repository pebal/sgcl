//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// txt: what a human expects of text and a byte does not give — the
// properties of a code point, the boundaries between graphemes, words and
// lines, normalization, the full case mappings, collation, the
// encodings, and the locale data of CLDR: numbers, currencies, plurals,
// lists and relative time (dates and times in a locale are time's).
// core stays underneath it (utf8, unicode, runes), and this module only
// adds. The module's families are tags a member lists in its body
// (family.h), their shared code the providers of txt/mixin/.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/txt/properties.h>
#include <sgcl/txt/bidi.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/catalog.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/diff.h>
#include <sgcl/txt/distance.h>
#include <sgcl/txt/encoding.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/fuzzy.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/html_text.h>
#include <sgcl/txt/identifier.h>
#include <sgcl/txt/idna.h>
#include <sgcl/txt/list_format.h>
#include <sgcl/txt/markdown.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/multi_search.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/number_parse.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/percent.h>
#include <sgcl/txt/plural.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/relative_time.h>
#include <sgcl/txt/search.h>
#include <sgcl/txt/segment.h>
#include <sgcl/txt/spell.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>
#include <sgcl/txt/tab_writer.h>
#include <sgcl/txt/transliterate.h>
#include <sgcl/txt/units.h>
// IWYU pragma: end_exports
