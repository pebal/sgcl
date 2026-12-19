#!/bin/sh
# The certificates of the TLS interoperability tests (tests/net/tls_interop.cpp):
# a CA (ECDSA P-256) and three leaves it signs, for localhost and 127.0.0.1 —
# Ed25519, ECDSA P-256 and RSA 2048 (CertificateVerify's rsa_pss_rsae) — each
# key in PKCS #8. Test keys only: they guard nothing. From the root of the tree:
#
#     sh tools/tls_testdata.sh tests/net/tls_testdata
#
# `leaf` and kinds after the directory make those server leaves alone, signed
# by the CA already there, the other files kept: ECDSA p384 and p521 (the
# leaf of P-521 and, for tests/net/tlsfuzzer, the one of P-384):
#
#     sh tools/tls_testdata.sh tests/net/tls_testdata leaf p384
set -e
out=${1:-tests/net/tls_testdata}
openssl=${OPENSSL:-/opt/homebrew/opt/openssl@3/bin/openssl}
mkdir -p "$out"
cd "$out"
if [ "$2" = leaf ]; then
    shift 2
    printf "subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1\nbasicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n" > leaf.ext
    for kind in "$@"; do
        case $kind in
            p384) "$openssl" genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-384 -out $kind.key ;;
            p521) "$openssl" genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-521 -out $kind.key ;;
            *) echo "unknown leaf kind $kind" >&2; exit 1 ;;
        esac
        "$openssl" req -new -key $kind.key -subj "/CN=localhost" -out $kind.csr
        "$openssl" x509 -req -in $kind.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 36500 -sha256 -extfile leaf.ext -out $kind.pem
        rm $kind.csr
    done
    rm -f leaf.ext ca.srl
    exit 0
fi
if [ "$2" = ed448 ]; then
    "$openssl" genpkey -algorithm ED448 -out ed448_ca.key
    "$openssl" req -x509 -new -key ed448_ca.key -days 36500 -subj "/CN=sgcl test CA ed448" \
        -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out ed448_ca.pem
    printf "subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1\nbasicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n" > leaf.ext
    printf "basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=clientAuth\n" > client.ext
    "$openssl" genpkey -algorithm ED448 -out ed448.key
    "$openssl" req -new -key ed448.key -subj "/CN=localhost" -out ed448.csr
    "$openssl" x509 -req -in ed448.csr -CA ed448_ca.pem -CAkey ed448_ca.key -CAcreateserial -days 36500 -extfile leaf.ext -out ed448.pem
    "$openssl" genpkey -algorithm ED448 -out client_ed448.key
    "$openssl" req -new -key client_ed448.key -subj "/CN=sgcl test client ed448" -out client_ed448.csr
    "$openssl" x509 -req -in client_ed448.csr -CA ed448_ca.pem -CAkey ed448_ca.key -CAcreateserial -days 36500 -extfile client.ext -out client_ed448.pem
    rm -f ed448.csr client_ed448.csr leaf.ext client.ext ed448_ca.srl
    exit 0
fi
"$openssl" genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out ca.key
"$openssl" req -x509 -new -key ca.key -sha256 -days 36500 -subj "/CN=sgcl test CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out ca.pem
printf "subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1\nbasicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n" > leaf.ext
for kind in ed25519 ecdsa rsa; do
    case $kind in
        ed25519) "$openssl" genpkey -algorithm ED25519 -out $kind.key ;;
        ecdsa) "$openssl" genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out $kind.key ;;
        rsa) "$openssl" genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out $kind.key ;;
    esac
    "$openssl" req -new -key $kind.key -subj "/CN=localhost" -out $kind.csr
    "$openssl" x509 -req -in $kind.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 36500 -sha256 -extfile leaf.ext -out $kind.pem
    rm $kind.csr
done
rm -f leaf.ext ca.srl

# Ed448 (c1-g3b): a CA of Ed448 and a server leaf and a client leaf it signs,
# so that a chain verifies by Ed448 signatures end to end. Made apart (the
# files above are kept): sh tools/tls_testdata.sh <dir> ed448
