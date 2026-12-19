# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The reference of data_url::to_string in tests/encoding/mime.cpp: Python's
# urllib.request opens each data: URL the library wrote (its DataHandler,
# the standard library, run as a program, python3 -I):
#
#   data_url_read.py <urls>
#
# One URL a line; for each, one line: the media type as the response's
# headers give it (get_content_type), each parameter as "name=<hex of its
# value in UTF-8>" (get_params, unquoted; an RFC 2231 value decoded by its
# charset; email takes the quotes off a value that both starts and ends
# with '"' a second time, so the test gives none such), then a tab and
# the bytes read in hex; or "error <why>".
import email.utils
import sys
import urllib.request


def main():
    for line in open(sys.argv[1], encoding='utf-8'):
        url = line.rstrip('\n')
        try:
            with urllib.request.urlopen(url) as r:
                body = r.read()
                msg = r.headers
        except Exception as e:
            print('error %s' % type(e).__name__)
            continue
        parts = [msg.get_content_type()]
        for name, value in (msg.get_params() or [])[1:]:
            if isinstance(value, tuple):
                value = email.utils.collapse_rfc2231_value(value)
            parts.append('%s=%s' % (name.lower(), value.encode('utf-8', 'surrogateescape').hex()))
        print(';'.join(parts) + '\t' + body.hex())


if __name__ == '__main__':
    main()
