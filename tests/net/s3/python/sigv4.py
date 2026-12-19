#!/usr/bin/env python3
# AWS Signature Version 4 written apart from net::sigv4, from the AWS
# documentation, for the tests: Python's hmac and hashlib. Two uses:
#
#   sigv4.py sign SECRET ACCESS REGION SERVICE AMZDATE METHOD URL PAYLOADHASH NAME:VALUE...
#       prints the Authorization of the request (the fields given, Host
#       from the URL; S3's path encoded once, another service's twice)
#   sigv4.py presign SECRET ACCESS REGION SERVICE AMZDATE METHOD URL EXPIRES [TOKEN]
#       prints the X-Amz-Signature of the URL presigned for EXPIRES
#       seconds (the query parameters of AWS's "Authenticating Requests:
#       Using Query Parameters", X-Amz-Security-Token among them when a
#       TOKEN is given; Host the one signed field; UNSIGNED-PAYLOAD)
#   sigv4.py put ENDPOINT BUCKET KEY BODY ACCESS SECRET REGION
#       a PUT then a GET of the object against a server, signed here, by
#       urllib; prints the GET's body
#   sigv4.py put-trailer ENDPOINT BUCKET KEY BODY ACCESS SECRET REGION MODE ALG CHUNK TAMPER
#       a PUT of an aws-chunked body with the checksum ALG (crc32, crc32c,
#       crc64nvme, sha1, sha256) in its trailer: MODE unsigned
#       (STREAMING-UNSIGNED-PAYLOAD-TRAILER, framed as botocore frames it)
#       or signed (STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER: each chunk's
#       signature, then the trailer's, AWS4-HMAC-SHA256-TRAILER over the
#       SHA-256 of "name:value\n"), chunks of CHUNK bytes; TAMPER none,
#       data (a byte of the last chunk changed after its signing), checksum
#       (a wrong checksum, signed as it is) or trailer (the checksum changed
#       after the trailer's signing). Prints the PUT's status and S3 error
#       code, then the checksum a GET with x-amz-checksum-mode gives
import base64
import datetime
import hashlib
import hmac
import sys
import urllib.error
import urllib.parse
import urllib.request


def hmac256(key, msg):
    return hmac.new(key, msg.encode(), hashlib.sha256).digest()


def encode(s, keep_slash):
    safe = "-._~" + ("/" if keep_slash else "")
    return urllib.parse.quote(s, safe=safe)


def canonical_query(query):
    pairs = []
    for item in query.split("&") if query else []:
        if not item:
            continue
        name, _, value = item.partition("=")
        pairs.append((encode(urllib.parse.unquote(name), False), encode(urllib.parse.unquote(value), False)))
    pairs.sort()
    return "&".join(n + "=" + v for n, v in pairs)


def authorization(secret, access, region, service, amzdate, method, url, payload, fields):
    u = urllib.parse.urlsplit(url)
    path = u.path or "/"
    if service == "s3":
        uri = encode(urllib.parse.unquote(path), True)
    else:
        uri = encode(path, True)
    headers = {"host": u.netloc}
    for name, value in fields:
        name = name.lower()
        value = " ".join(value.split())
        headers[name] = headers[name] + "," + value if name in headers and name != "host" else value
    names = sorted(headers)
    canonical = "\n".join([method, uri, canonical_query(u.query)] + [n + ":" + headers[n] for n in names] + ["", ";".join(names), payload])
    day = amzdate[:8]
    scope = day + "/" + region + "/" + service + "/aws4_request"
    to_sign = "AWS4-HMAC-SHA256\n" + amzdate + "\n" + scope + "\n" + hashlib.sha256(canonical.encode()).hexdigest()
    key = hmac256(hmac256(hmac256(hmac256(("AWS4" + secret).encode(), day), region), service), "aws4_request")
    sig = hmac.new(key, to_sign.encode(), hashlib.sha256).hexdigest()
    return "AWS4-HMAC-SHA256 Credential=" + access + "/" + scope + ", SignedHeaders=" + ";".join(names) + ", Signature=" + sig


def presign_signature(secret, access, region, service, amzdate, method, url, expires, token):
    u = urllib.parse.urlsplit(url)
    path = u.path or "/"
    uri = encode(urllib.parse.unquote(path), True) if service == "s3" else encode(path, True)
    day = amzdate[:8]
    scope = day + "/" + region + "/" + service + "/aws4_request"
    params = [("X-Amz-Algorithm", "AWS4-HMAC-SHA256"), ("X-Amz-Credential", access + "/" + scope), ("X-Amz-Date", amzdate),
              ("X-Amz-Expires", expires), ("X-Amz-SignedHeaders", "host")]
    if token is not None:
        params.append(("X-Amz-Security-Token", token))
    query = "&".join(([u.query] if u.query else []) + [n + "=" + encode(v, False) for n, v in params])
    canonical = "\n".join([method, uri, canonical_query(query), "host:" + u.netloc, "", "host", "UNSIGNED-PAYLOAD"])
    to_sign = "AWS4-HMAC-SHA256\n" + amzdate + "\n" + scope + "\n" + hashlib.sha256(canonical.encode()).hexdigest()
    key = hmac256(hmac256(hmac256(hmac256(("AWS4" + secret).encode(), day), region), service), "aws4_request")
    return hmac.new(key, to_sign.encode(), hashlib.sha256).hexdigest()


def request(endpoint, method, path, body, access, secret, region):
    url = endpoint + path
    amzdate = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    payload = hashlib.sha256(body).hexdigest()
    fields = [("x-amz-date", amzdate), ("x-amz-content-sha256", payload)]
    auth = authorization(secret, access, region, "s3", amzdate, method, url, payload, fields)
    req = urllib.request.Request(url, data=body if method == "PUT" else None, method=method)
    for name, value in fields:
        req.add_header(name, value)
    req.add_header("Authorization", auth)
    with urllib.request.urlopen(req) as r:
        return r.read()


def crc_reflected(data, poly, width):
    mask = (1 << width) - 1
    c = mask
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ poly if c & 1 else c >> 1
    return c ^ mask


def checksum(alg, data):
    if alg == "crc32":
        raw = crc_reflected(data, 0xEDB88320, 32).to_bytes(4, "big")
    elif alg == "crc32c":
        raw = crc_reflected(data, 0x82F63B78, 32).to_bytes(4, "big")
    elif alg == "crc64nvme":
        raw = crc_reflected(data, 0x9A6C9329AC4BC9B5, 64).to_bytes(8, "big")
    elif alg == "sha1":
        raw = hashlib.sha1(data).digest()
    else:
        raw = hashlib.sha256(data).digest()
    return base64.b64encode(raw).decode()


def put_trailer(endpoint, bucket, key, body, access, secret, region, mode, alg, chunk, tamper):
    path = "/" + bucket + "/" + encode(key, True)
    url = endpoint + path
    amzdate = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    day = amzdate[:8]
    scope = day + "/" + region + "/s3/aws4_request"
    payload = "STREAMING-UNSIGNED-PAYLOAD-TRAILER" if mode == "unsigned" else "STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER"
    name = "x-amz-checksum-" + alg
    fields = [("x-amz-date", amzdate), ("x-amz-content-sha256", payload), ("content-encoding", "aws-chunked"),
              ("x-amz-decoded-content-length", str(len(body))), ("x-amz-trailer", name)]
    auth = authorization(secret, access, region, "s3", amzdate, "PUT", url, payload, fields)
    seed = auth.rsplit("Signature=", 1)[1]
    key_bytes = hmac256(hmac256(hmac256(hmac256(("AWS4" + secret).encode(), day), region), "s3"), "aws4_request")
    value = checksum(alg, body)
    if tamper == "checksum":
        value = checksum(alg, body + b"x")
    out = b""
    previous = seed
    pieces = [body[i:i + chunk] for i in range(0, len(body), chunk)] + [b""]
    for n, piece in enumerate(pieces):
        if mode == "unsigned":
            out += b"%x\r\n" % len(piece)
        else:
            to_sign = "\n".join(["AWS4-HMAC-SHA256-PAYLOAD", amzdate, scope, previous, hashlib.sha256(b"").hexdigest(), hashlib.sha256(piece).hexdigest()])
            sig = hmac.new(key_bytes, to_sign.encode(), hashlib.sha256).hexdigest()
            previous = sig
            out += b"%x;chunk-signature=%s\r\n" % (len(piece), sig.encode())
        if piece:
            if tamper == "data" and n == len(pieces) - 2:
                piece = piece[:-1] + bytes([piece[-1] ^ 1])
            out += piece + b"\r\n"
    sent_value = value
    if mode == "signed":
        to_sign = "\n".join(["AWS4-HMAC-SHA256-TRAILER", amzdate, scope, previous, hashlib.sha256((name + ":" + value + "\n").encode()).hexdigest()])
        trailer_sig = hmac.new(key_bytes, to_sign.encode(), hashlib.sha256).hexdigest()
        if tamper == "trailer":
            sent_value = checksum(alg, body + b"y")
        out += (name + ":" + sent_value + "\r\n").encode()
        out += ("x-amz-trailer-signature:" + trailer_sig + "\r\n").encode()
    else:
        out += (name + ":" + sent_value + "\r\n").encode()
    out += b"\r\n"
    req = urllib.request.Request(url, data=out, method="PUT")
    for n_, v in fields:
        req.add_header(n_, v)
    req.add_header("Authorization", auth)
    try:
        with urllib.request.urlopen(req) as r:
            print(r.status, r.headers.get(name, ""))
    except urllib.error.HTTPError as e:
        text = e.read().decode()
        code = text.split("<Code>", 1)[1].split("</Code>", 1)[0] if "<Code>" in text else ""
        print(e.code, code)
        return
    get = urllib.request.Request(url, method="HEAD")
    payload = hashlib.sha256(b"").hexdigest()
    gfields = [("x-amz-date", amzdate), ("x-amz-content-sha256", payload), ("x-amz-checksum-mode", "ENABLED")]
    get.add_header("Authorization", authorization(secret, access, region, "s3", amzdate, "HEAD", url, payload, gfields))
    for n_, v in gfields:
        get.add_header(n_, v)
    with urllib.request.urlopen(get) as r:
        print(r.headers.get(name, ""), value)


def main():
    if sys.argv[1] == "sign":
        secret, access, region, service, amzdate, method, url, payload = sys.argv[2:10]
        fields = [a.split(":", 1) for a in sys.argv[10:]]
        print(authorization(secret, access, region, service, amzdate, method, url, payload, fields))
    elif sys.argv[1] == "presign":
        secret, access, region, service, amzdate, method, url, expires = sys.argv[2:10]
        token = sys.argv[10] if len(sys.argv) > 10 else None
        print(presign_signature(secret, access, region, service, amzdate, method, url, expires, token))
    elif sys.argv[1] == "put":
        endpoint, bucket, key, body, access, secret, region = sys.argv[2:9]
        path = "/" + bucket + "/" + encode(key, True)
        request(endpoint, "PUT", path, body.encode(), access, secret, region)
        print(request(endpoint, "GET", path, b"", access, secret, region).decode())
    elif sys.argv[1] == "put-trailer":
        endpoint, bucket, key, body, access, secret, region, mode, alg, chunk, tamper = sys.argv[2:13]
        put_trailer(endpoint, bucket, key, body.encode(), access, secret, region, mode, alg, int(chunk), tamper)


main()
