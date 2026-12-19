# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The OOXML encryption oracle of tests/office/encryption.cpp: msoffcrypto-tool
# (the scratch venv's ~/Programming/oracles/venv-g14, run as a program,
# python3 -I). Passwords are given in hex (UTF-8 bytes), so that no shell
# quoting changes them:
#
#   crypto_oracle.py decrypt <in> <out> <password-hex>   the plain package (agile or standard)
#   crypto_oracle.py encrypt <in> <out> <password-hex>   the package encrypted (agile, as msoffcrypto writes it)
import os
import subprocess
import sys


def main():
    if len(sys.argv) != 5 or sys.argv[1] not in ('decrypt', 'encrypt'):
        print('usage: crypto_oracle.py decrypt|encrypt <in> <out> <password-hex>')
        sys.exit(2)
    what, src, dst, pw = sys.argv[1], sys.argv[2], sys.argv[3], bytes.fromhex(sys.argv[4]).decode('utf-8')
    tool = os.path.join(os.path.dirname(sys.executable), 'msoffcrypto-tool')
    args = [tool, '-p', pw] + (['-e'] if what == 'encrypt' else []) + [src, dst]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        print('failed:', r.stdout, r.stderr)
        sys.exit(1)
    print('ok')


main()
