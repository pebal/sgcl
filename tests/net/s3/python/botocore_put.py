#!/usr/bin/env python3
# botocore's own PutObject with a checksum in the aws-chunked trailer, for
# the tests: botocore signs and serializes the request (its SigV4 signer,
# its AwsChunkedWrapper, STREAMING-UNSIGNED-PAYLOAD-TRAILER, which it uses
# over https only, so the client is given an https endpoint; the request
# is caught before it is sent). With awscrt beside it, botocore signs S3
# with awscrt's signer and computes CRC32C and CRC64NVME through it. botocore has no signed-trailer form
# (STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER): its httpchecksum.py says
# "We only support unsigned trailer checksums currently".
#
#   botocore_put.py show PORT BUCKET KEY BODY ACCESS SECRET ALGORITHM AMZDATE
#       the request botocore makes at the fixed time AMZDATE
#       (YYYYMMDDTHHMMSSZ): one "name: value" line per field, an empty
#       line, the body in hex
#   botocore_put.py send PORT BUCKET KEY BODY ACCESS SECRET ALGORITHM
#       the request made now, its exact fields and bytes sent to
#       127.0.0.1:PORT over plain HTTP (Transfer-Encoding: chunked as
#       botocore sends it); prints the status and the S3 error code
import datetime
import http.client
import importlib
import sys

import botocore.auth
import botocore.config
import botocore.session


def prepared(port, bucket, key, body, access, secret, algorithm, at=None):
    if at is not None:
        fixed = datetime.datetime.strptime(at, "%Y%m%dT%H%M%SZ").replace(tzinfo=datetime.timezone.utc)

        def clock(remove_tzinfo=True):
            return fixed.replace(tzinfo=None) if remove_tzinfo else fixed

        # botocore's signer, and awscrt's when botocore has it (it signs S3 then)
        botocore.auth.get_current_datetime = clock
        try:
            importlib.import_module("botocore.crt.auth").get_current_datetime = clock
        except ImportError:
            pass
    session = botocore.session.get_session()
    config = botocore.config.Config(s3={"addressing_style": "path"}, request_checksum_calculation="when_supported", retries={"max_attempts": 0})
    client = session.create_client("s3", region_name="us-east-1", endpoint_url="https://127.0.0.1:%d" % port, aws_access_key_id=access,
                                   aws_secret_access_key=secret, config=config)
    caught = {}

    class Stop(Exception):
        pass

    def catch(request, **kwargs):
        caught["request"] = request
        raise Stop()

    client.meta.events.register("before-send.s3.PutObject", catch)
    try:
        client.put_object(Bucket=bucket, Key=key, Body=body.encode(), ChecksumAlgorithm=algorithm.upper())
    except Stop:
        pass
    r = caught["request"]
    data = r.body.read() if hasattr(r.body, "read") else (r.body or b"")
    return r, data


def main():
    mode = sys.argv[1]
    port, bucket, key, body, access, secret, algorithm = int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], sys.argv[7], sys.argv[8]
    if mode == "show":
        r, data = prepared(port, bucket, key, body, access, secret, algorithm, sys.argv[9])
        for name, value in r.headers.items():
            print("%s: %s" % (name, value.decode() if isinstance(value, bytes) else value))
        print()
        print(data.hex())
    else:
        r, data = prepared(port, bucket, key, body, access, secret, algorithm)
        target = r.url.split("://", 1)[1]
        target = target[target.index("/"):]
        conn = http.client.HTTPConnection("127.0.0.1", port)
        conn.putrequest(r.method, target, skip_host=True, skip_accept_encoding=True)
        if not any(name.lower() == "host" for name in r.headers.keys()):
            conn.putheader("Host", "127.0.0.1:%d" % port)   # what botocore signed: the URL's host (awscrt's signer sets it itself)
        for name, value in r.headers.items():
            conn.putheader(name, value)
        conn.endheaders()
        # Transfer-Encoding: chunked, as botocore's own sender writes it
        conn.send(b"%x\r\n%s\r\n0\r\n\r\n" % (len(data), data))
        res = conn.getresponse()
        text = res.read().decode()
        code = text.split("<Code>", 1)[1].split("</Code>", 1)[0] if "<Code>" in text else ""
        print(res.status, code)


main()
