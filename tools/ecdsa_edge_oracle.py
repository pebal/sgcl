# The table of tests/crypto/ecdsa_inverse.cpp: ECDSA signatures whose s is 1 or n - 1, made by choosing the digest:
# s = k^-1 (e + r d) = target  <=>  e = k target - r d (mod n). Affine curve
# arithmetic of Python's integers (an oracle independent of the C++ code).
curves = {
 'P256': dict(p=2**256 - 2**224 + 2**192 + 2**96 - 1, a=-3,
   n=0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551,
   gx=0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296,
   gy=0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5, size=32, shift=0),
 'P384': dict(p=2**384 - 2**128 - 2**96 + 2**32 - 1, a=-3,
   n=0xffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973,
   gx=0xaa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7,
   gy=0x3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f, size=48, shift=0),
 'P521': dict(p=2**521 - 1, a=-3,
   n=0x01fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffa51868783bf2f966b7fcc0148f709a5d03bb5c9b8899c47aebb6fb71e91386409,
   gx=0x00c6858e06b70404e9cd9e3ecb662395b4429c648139053fb521f828af606b4d3dbaa14b5e77efe75928fe1dc127a2ffa8de3348b3c1856a429bf97e7e31c2e5bd66,
   gy=0x011839296a789a3bc0045c8a5fb42c7d1bd998f54449579b446817afbd17273e662c97ee72995ef42640c550b9013fad0761353c7086a272c24088be94769fd16650, size=66, shift=7),
}
def add(P, Q, c):
    if P is None: return Q
    if Q is None: return P
    p = c['p']
    if P[0] == Q[0]:
        if (P[1] + Q[1]) % p == 0: return None
        l = (3 * P[0] * P[0] + c['a']) * pow(2 * P[1], -1, p) % p
    else:
        l = (Q[1] - P[1]) * pow(Q[0] - P[0], -1, p) % p
    x = (l * l - P[0] - Q[0]) % p
    return (x, (l * (P[0] - x) - P[1]) % p)
def mul(k, P, c):
    R = None
    while k:
        if k & 1: R = add(R, P, c)
        P = add(P, P, c); k >>= 1
    return R
import hashlib
for name, c in curves.items():
    n, G = c['n'], (c['gx'], c['gy'])
    d = int.from_bytes(hashlib.sha512(name.encode() + b' d').digest() * 2, 'big') % n
    Q = mul(d, G, c)
    for target in (1, n - 1):
        k = int.from_bytes(hashlib.sha512(name.encode() + b' k' + str(target).encode()).digest() * 2, 'big') % n
        r = mul(k, G, c)[0] % n
        e = (k * target - r * d) % n
        digest = (e << c['shift']).to_bytes(c['size'], 'big')
        sz = c['size']
        pub = '04' + Q[0].to_bytes(sz, 'big').hex() + Q[1].to_bytes(sz, 'big').hex()
        sig = r.to_bytes(sz, 'big').hex() + target.to_bytes(sz, 'big').hex()
        # check: s^-1 (e G + r Q) has x = r
        w = pow(target, -1, n)
        X = add(mul(e * w % n, G, c), mul(r * w % n, Q, c), c)
        assert X[0] % n == r
        print('{"%s", %s, "%s",\n "%s",\n "%s"},' % (name, 's1' if target == 1 else 'sn1', pub, digest.hex(), sig))
