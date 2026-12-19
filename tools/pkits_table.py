#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The tests of section 4 of NIST's Public Key Interoperability Test Suite
(PKITS, version 1.0.1), read from the suite's own document, PKITS.pdf, into
the table tests/crypto/x509_pkits.cpp runs them by (DESIGN 1207):

  - the number and the title of each test ("4.1.2", "Invalid CA Signature
    Test2");
  - the objects of its certification path, as the document lists them under
    "Certification Path", each turned into the file of PKITS_data.zip that
    holds it (its name without spaces and hyphens: "Bad Signed CA Cert" is
    certs/BadSignedCACert.crt, "Bad Signed CA CRL" crls/BadSignedCACRL.crl),
    the certificates in the document's order (the trust anchor first, the
    end entity last) and the CRLs apart;
  - the result the document states for the default settings of its section 3
    (initial-policy-set any-policy, the three indicators false):
      valid / invalid  "The path should (not) validate successfully" (and the
                       document's own spellings "not should validate", "should
                       be rejected"); where the description lists numbered
                       inputs, the item that is the default settings alone;
      either           a result that depends on a capability of the
                       application ("If the application can process the
                       policyConstraints extension ..."): both answers
                       conform;
      other_settings   a test whose numbered inputs all change the default
                       settings (an initial-policy-set, initial-explicit-policy
                       set): the library has no such inputs.
    A conditional result on the initial-policy-set is read for its
    default, any-policy.

    python3 -I tools/pkits_table.py <PKITS.pdf> <PKITS_data.zip> <out.h>

The PDF's text is read by the decoder below, written for this document from
the PDF specification (ISO 32000-1, sections 7.3 to 7.5 for the file's
objects and streams, 9.4 for the text operators, 9.10.3 for a font's
ToUnicode map): the page tree, each page's content streams (FlateDecode,
through zlib), the strings of Tj, TJ, ' and " in the fonts' ToUnicode codes,
gathered into lines by their baseline. It reads what this document holds and
no more (no object streams, no cross-reference streams, no other filter):
anything else fails the run.

What it checks: every object of a path names a file of the zip; every test
has a path, a procedure and an expected result; a title starting "Valid" is
never read invalid nor one starting "Invalid" valid; the count of tests is
the document's (224). The written table, read back, gives what was read; an
output already there whose data differs stops the run (the data of a
published suite does not change).

The data is a work of NIST, an agency of the United States government, and
under 17 U.S.C. 105 not subject to copyright in the United States; the
document states no terms. Nothing of the suite's certificates or CRLs is
written: the table names files of the zip, which the test reads where the
suite lies (~/Programming/oracles/pkits).
"""
import re
import sys
import zipfile
import zlib

EXPECTED_TESTS = 224


def fail(message):
    sys.stderr.write("pkits_table: " + message + "\n")
    sys.exit(1)


# --- the PDF's text -----------------------------------------------------------

class Pdf:
    def __init__(self, data):
        self.data = data
        self.offsets = {}
        # the last definition of an object wins: an update appends its new
        # version after the old one (ISO 32000-1, 7.5.6)
        for m in re.finditer(rb'(?<![0-9])(\d+) (\d+) obj\b', data):
            self.offsets[int(m.group(1))] = m.end()
        if re.search(rb'/Type\s*/(ObjStm|XRef)\b', data):
            fail("the document holds object or cross-reference streams, which this decoder does not read")
        self.fonts = {}

    def body(self, n):
        if n not in self.offsets:
            fail("no object %d" % n)
        at = self.offsets[n]
        end = self.data.find(b'endobj', at)
        if end < 0:
            fail("object %d has no end" % n)
        return self.data[at:end]

    def integer(self, text):
        text = text.strip()
        m = re.match(rb'(\d+) 0 R$', text)
        if m:
            return int(self.body(int(m.group(1))).strip())
        return int(text)

    def stream(self, n):
        b = self.body(n)
        k = b.find(b'stream')
        if k < 0:
            fail("object %d is not a stream" % n)
        head = b[:k]
        m = re.search(rb'/Length\s*(\d+ 0 R|\d+)', head)
        if not m:
            fail("stream %d has no length" % n)
        length = self.integer(m.group(1))
        at = self.offsets[n] + k + 6
        if self.data[at:at + 2] == b'\r\n':
            at += 2
        elif self.data[at:at + 1] in (b'\n', b'\r'):
            at += 1
        raw = self.data[at:at + length]
        filters = re.findall(rb'/Filter\s*\[?\s*/(\w+)', head)
        if filters == [b'FlateDecode']:
            return zlib.decompress(raw)
        if filters:
            fail("stream %d has a filter this decoder does not read: %r" % (n, filters))
        return raw

    def to_unicode(self, font):
        if font in self.fonts:
            return self.fonts[font]
        m = re.search(rb'/ToUnicode\s*(\d+) 0 R', self.body(font))
        table = None
        if m:
            table = {}
            cmap = self.stream(int(m.group(1)))
            for block in re.findall(rb'beginbfchar(.*?)endbfchar', cmap, re.S):
                for a, b in re.findall(rb'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>', block):
                    table[int(a, 16)] = bytes.fromhex(b.decode()).decode('utf-16-be')
            for block in re.findall(rb'beginbfrange(.*?)endbfrange', cmap, re.S):
                for a, b, c in re.findall(rb'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>', block):
                    first, last, to = int(a, 16), int(b, 16), int(c, 16)
                    for code in range(first, last + 1):
                        table[code] = chr(to + code - first)
        self.fonts[font] = table
        return table

    def pages(self):
        root = None
        for m in re.finditer(rb'/Root\s*(\d+) 0 R', self.data):
            root = int(m.group(1))
        if root is None:
            fail("no document catalog")
        top = re.search(rb'/Pages\s*(\d+) 0 R', self.body(root))
        out = []
        stack = [int(top.group(1))]
        while stack:
            n = stack.pop()
            b = self.body(n)
            if re.search(rb'/Type\s*/Pages\b', b):
                kids = re.search(rb'/Kids\s*\[(.*?)\]', b, re.S).group(1)
                stack.extend(reversed([int(r) for r in re.findall(rb'(\d+) 0 R', kids)]))
            else:
                out.append(n)
        return out

    def page_fonts(self, page):
        b = self.body(page)
        m = re.search(rb'/Resources\s*(\d+) 0 R', b)
        res = self.body(int(m.group(1))) if m else b
        fonts = {}
        fm = re.search(rb'/Font\s*<<(.*?)>>', res, re.S)
        if not fm:
            ref = re.search(rb'/Font\s*(\d+) 0 R', res)
            if ref:
                fm = re.search(rb'<<(.*?)>>', self.body(int(ref.group(1))), re.S)
        if fm:
            for name, ref in re.findall(rb'/([^\s/<>\[\]()]+)\s*(\d+) 0 R', fm.group(1)):
                fonts[name] = int(ref)
        return fonts

    def page_contents(self, page):
        b = self.body(page)
        m = re.search(rb'/Contents\s*(\[.*?\]|\d+ 0 R)', b, re.S)
        if not m:
            return b''
        return b'\n'.join(self.stream(int(r)) for r in re.findall(rb'(\d+) 0 R', m.group(1)))


TOKEN = re.compile(rb'\((?:\\.|[^\\)])*\)|<[0-9A-Fa-f\s]*>|\[|\]|/[^\s/\[\]()<>]+|[-+]?\d*\.?\d+|[A-Za-z\'"*]+', re.S)
NUMBER = re.compile(rb'[-+]?\d*\.?\d+$')


def literal(s):
    """The bytes of a literal string (ISO 32000-1, 7.3.4.2) without its parentheses"""
    out = bytearray()
    i = 0
    while i < len(s):
        c = s[i]
        if c != 0x5c:
            out.append(c)
            i += 1
            continue
        i += 1
        if i == len(s):
            break
        c = s[i]
        if 0x30 <= c <= 0x37:
            v = 0
            j = i
            while j < len(s) and j < i + 3 and 0x30 <= s[j] <= 0x37:
                v = v * 8 + s[j] - 0x30
                j += 1
            out.append(v & 0xFF)
            i = j
            continue
        out.append({0x6e: 10, 0x72: 13, 0x74: 9, 0x62: 8, 0x66: 12}.get(c, c))
        i += 1
    return bytes(out)


def page_lines(pdf, page):
    fonts = pdf.page_fonts(page)
    font = None
    operands = []
    pieces = []                      # (baseline, x, text)
    line_x = line_y = 0.0
    leading = 0.0

    def show(raw):
        table = pdf.to_unicode(fonts[font]) if font in fonts else None
        if table is None:
            return raw.decode('latin-1')
        return ''.join(table.get(c, ' ') for c in raw)

    def string_of(tok):
        if tok[:1] == b'(':
            return show(literal(tok[1:-1]))
        return show(bytes.fromhex(re.sub(rb'\s', b'', tok[1:-1]).decode()))

    for tok in TOKEN.findall(pdf.page_contents(page)):
        if tok[:1] in (b'(', b'<', b'[', b']', b'/') or NUMBER.match(tok):
            operands.append(tok)
            continue
        op = tok
        if op == b'BT':
            line_x = line_y = 0.0
        elif op == b'Tf' and len(operands) >= 2:
            font = operands[-2][1:]
        elif op in (b'Td', b'TD') and len(operands) >= 2:
            line_x += float(operands[-2])
            line_y += float(operands[-1])
            if op == b'TD':
                leading = -float(operands[-1])
        elif op == b'Tm' and len(operands) >= 6:
            line_x = float(operands[-2])
            line_y = float(operands[-1])
        elif op == b'TL' and operands:
            leading = float(operands[-1])
        elif op in (b'T*', b"'", b'"'):
            line_y -= leading
        if op in (b'Tj', b"'", b'"') and operands:
            pieces.append((round(line_y), line_x, string_of(operands[-1])))
        elif op == b'TJ':
            i = len(operands) - 1
            while i >= 0 and operands[i] != b'[':
                i -= 1
            text = []
            for t in operands[i + 1:]:
                if t[:1] in (b'(', b'<'):
                    text.append(string_of(t))
                elif NUMBER.match(t) and float(t) < -200:
                    text.append(' ')      # a gap wider than a fifth of the font's size: a space
            pieces.append((round(line_y), line_x, ''.join(text)))
        operands = []
    rows = {}
    for y, x, text in pieces:
        rows.setdefault(y, []).append((x, text))
    return [''.join(t for _, t in sorted(rows[y])) for y in sorted(rows, reverse=True)]


def document_lines(path):
    pdf = Pdf(open(path, 'rb').read())
    lines = []
    for page in pdf.pages():
        for line in page_lines(pdf, page):
            line = line.replace('\t', ' ').replace('�', ' ').replace('•', ' • ')
            line = re.sub(r'\s+', ' ', line).strip()
            if line and not re.fullmatch(r'\d+', line):   # page numbers and footnote marks
                lines.append(line)
    return lines


# --- the tests of section 4 ---------------------------------------------------

TEST_HEADER = re.compile(r'^(4\.\d+\.\d+) ([A-Za-z].*? Test\d+)$')


def section_four(lines):
    try:
        start = next(i for i, l in enumerate(lines) if l == '4 Certification Path Validation Tests')
        end = next(i for i, l in enumerate(lines) if l == '5 Relationship to Previous Test Suite')
    except StopIteration:
        fail("section 4 not found")
    out = []
    i = start
    while i < end:
        line = lines[i]
        # a number alone on its line is the heading of the line after it
        if re.fullmatch(r'4\.\d+(\.\d+)?', line) and i + 1 < end:
            line = line + ' ' + lines[i + 1].lstrip('• ')
            i += 1
        # a heading on the line of the text before it
        out.extend(re.split(r' (?=4\.\d+\.\d+ [A-Za-z][^.]*? Test\d+\b)', line))
        i += 1
    return out


def part(text, key, stops):
    at = text.find(key)
    if at < 0:
        return None
    end = len(text)
    for s in stops:
        k = text.find(s, at + len(key))
        if k >= 0:
            end = min(end, k)
    return text[at + len(key):end]


NEGATIVE = re.compile(r'should not (?:validate|be validated)|not should validate|should be rejected')
POSITIVE = re.compile(r'(?<!not )should validate successfully')


def verdict_of(number, title, description, expected):
    numbered = re.findall(r'(\d+)\. (default settings[^.]*?) ?\. The path should (not )?validate', description)
    if numbered:
        plain = [n for n in numbered if n[1].strip() == 'default settings']
        if plain:
            return ('invalid' if plain[0][2] else 'valid'), ''
        return 'other_settings', 'every input the test lists changes the default settings (initial-policy-set, initial-explicit-policy)'
    # a result that depends on the settings, read for the defaults: the
    # initial-policy-set any-policy, the initial-explicit-policy indicator
    # not set
    default_branch = re.search(r'If the initial-policy-set is any-?policy or otherwise includes [^.]*?the path should (not )?validate', expected)
    if not default_branch:
        default_branch = re.search(r'If the initial-explicit-policy indicator is not set,? then the path should (not )?validate', expected)
    if not default_branch and re.search(r'If the initial-explicit-policy indicator is set [^.]*?then the path should be rejected, otherwise it should validate successfully', expected):
        return 'valid', ''
    if not default_branch and re.search(r'If the initial-policy-set does not include [^.]*?then the path should be rejected, otherwise it should validate successfully', expected):
        return 'valid', ''
    neg = bool(NEGATIVE.search(expected))
    pos = bool(POSITIVE.search(expected))
    if neg and pos:
        if default_branch:
            return ('invalid' if default_branch.group(1) else 'valid'), ''
        m = re.search(r'If the application (?:can|is able to) process (?:the )?(\w+)', expected)
        if not m:
            fail("%s: a conditional result this table cannot read: %s" % (number, expected))
        return 'either', 'the result depends on whether the application processes ' + m.group(1)
    if neg:
        return 'invalid', ''
    if pos:
        return 'valid', ''
    fail("%s: no result read: %s" % (number, expected))


def read_tests(lines, names):
    tests = []
    cur = None
    for line in section_four(lines):
        m = TEST_HEADER.match(line)
        if m:
            cur = {'number': m.group(1), 'title': m.group(2), 'lines': []}
            tests.append(cur)
            continue
        if re.match(r'^4\.\d+ [A-Z]', line):
            cur = None
            continue
        if cur is not None:
            cur['lines'].append(line)
    out = []
    for t in tests:
        text = '\n'.join(t['lines'])
        path = part(text, 'Certification Path:', ['Procedure:', 'Expected Result:'])
        expected = part(text, 'Expected Result:', ['Certification Path:', 'Procedure:'])
        description = part(text, '', ['Procedure:'])
        if path is None or expected is None or 'Procedure:' not in text:
            fail("%s %s: no path, procedure or expected result" % (t['number'], t['title']))
        expected = re.sub(r'\s+', ' ', expected.replace('-\n-\n', '').replace('\n-\n', '').replace('-\n', '').replace('\n', ' '))
        description = re.sub(r'\s+', ' ', description.replace('\n', ' '))
        path = path.replace('\n', ' ')
        if 'following objects:' not in path:
            fail("%s: the path's list not found" % t['number'])
        path = path.split('following objects:', 1)[1]
        certs, crls = [], []
        ended = False
        for item in path.split('•')[1:]:
            for obj in item.split(','):
                obj = re.sub(r'\s*-\s*', '-', obj).strip()
                if not obj or ended:
                    continue
                # the longest run of words from the start that names a file;
                # words after it are the text that follows the list (the
                # last object's line runs into the next paragraph)
                words = obj.split(' ')
                for k in range(len(words), 0, -1):
                    stem = ''.join(words[:k]).replace('-', '')
                    if 'certs/' + stem + '.crt' in names:
                        certs.append(stem)
                        break
                    if 'crls/' + stem + '.crl' in names:
                        crls.append(stem)
                        break
                else:
                    fail("%s: the object %r is no file of the zip" % (t['number'], obj))
                if k < len(words):
                    ended = True
        if len(certs) < 2 or certs[0] != 'TrustAnchorRootCertificate':
            fail("%s: a path that does not start at the trust anchor: %r" % (t['number'], certs))
        verdict, note = verdict_of(t['number'], t['title'], description, expected)
        first = t['title'].split()[0]
        if (first == 'Valid' and verdict == 'invalid') or (first == 'Invalid' and verdict == 'valid'):
            fail("%s %s: read %s" % (t['number'], t['title'], verdict))
        out.append({'number': t['number'], 'title': t['title'], 'verdict': verdict, 'note': note, 'certs': certs, 'crls': crls})
    if len(out) != EXPECTED_TESTS:
        fail("%d tests read, the document has %d" % (len(out), EXPECTED_TESTS))
    return out


# --- the table ------------------------------------------------------------------

HEAD = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Data: NIST, Public Key Interoperability Test Suite (PKITS), Certification Path Validation, version 1.0.1, section 4; a work of the United States government (17 U.S.C. 105)
// Generated by tools/pkits_table.py from PKITS.pdf and the names of PKITS_data.zip: do not edit.
// Per test: its number and title, the result the document states for the
// default settings (valid, invalid; either where it depends on what the
// application processes; other_settings where every input it lists changes
// them), the certificates of its path (the trust anchor first, the end entity
// last) and its CRLs, as the stems of the zip's certs/*.crt and crls/*.crl.
#pragma once

namespace pkits {
    enum class verdict { valid, invalid, either, other_settings };

    struct test {
        const char* number;
        const char* title;
        verdict expected;
        const char* note;
        const char* certs;   // stems, separated by a space
        const char* crls;
    };

    inline constexpr test tests[] = {
"""

TAIL = """    };
}
"""


def c_string(s):
    if any(c in s for c in '"\\') or any(ord(c) < 32 or ord(c) > 126 for c in s):
        fail("a text outside printable ASCII: %r" % s)
    return '"' + s + '"'


def render(tests):
    rows = []
    for t in tests:
        rows.append('        {%s, %s, verdict::%s, %s,\n         %s,\n         %s},\n' % (
            c_string(t['number']), c_string(t['title']), t['verdict'], c_string(t['note']),
            c_string(' '.join(t['certs'])), c_string(' '.join(t['crls']))))
    return HEAD + ''.join(rows) + TAIL


def read_back(text):
    rows = re.findall(r'\{("[^"]*"), ("[^"]*"), verdict::(\w+), ("[^"]*"),\s*("[^"]*"),\s*("[^"]*")\}', text)
    return [{'number': r[0][1:-1], 'title': r[1][1:-1], 'verdict': r[2], 'note': r[3][1:-1],
             'certs': r[4][1:-1].split(), 'crls': r[5][1:-1].split()} for r in rows]


def main():
    if len(sys.argv) != 4:
        fail("usage: pkits_table.py <PKITS.pdf> <PKITS_data.zip> <out.h>")
    names = set(zipfile.ZipFile(sys.argv[2]).namelist())
    tests = read_tests(document_lines(sys.argv[1]), names)
    text = render(tests)
    if read_back(text) != tests:
        fail("the table written does not read back as what was read")
    try:
        old = open(sys.argv[3], encoding='utf-8').read()
    except FileNotFoundError:
        old = None
    if old is not None and old != text:
        a, b = old.splitlines(), text.splitlines()
        first = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
        fail("%s differs from what the document gives, first at line %d; nothing written" % (sys.argv[3], first + 1))
    with open(sys.argv[3], 'w', encoding='utf-8') as f:
        f.write(text)
    counts = {}
    for t in tests:
        counts[t['verdict']] = counts.get(t['verdict'], 0) + 1
    print("pkits_table: %d tests: %s" % (len(tests), ", ".join("%s %d" % kv for kv in sorted(counts.items()))))


if __name__ == '__main__':
    main()
