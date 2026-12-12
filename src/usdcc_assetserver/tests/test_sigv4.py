"""The signing against the examples AWS publishes for S3.

Their requests and signatures are in "Signature Calculations for the Authorization Header:
Transferring Payload in a Single Chunk" and "Authenticating Requests: Using Query Parameters"
of the Amazon S3 API Reference. A signature there that this code also arrives at is one a
store will take.
"""

import hashlib
import sys
import unittest
from datetime import UTC, datetime
from pathlib import Path
from urllib.parse import parse_qsl, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from usdcc_assetserver import sigv4

KEYS = sigv4.Keys("AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY")
ENDPOINT = "https://examplebucket.s3.amazonaws.com"
NOW = datetime(2013, 5, 24, tzinfo=UTC)


def signature_in(headers: dict[str, str]) -> str:
    return headers["authorization"].rsplit("Signature=", 1)[1]


class Headers(unittest.TestCase):
    def test_get_with_a_range(self) -> None:
        sent = sigv4.sign(KEYS, "GET", ENDPOINT, "/test.txt", now=NOW, headers={"Range": "bytes=0-9"})
        self.assertEqual(signature_in(sent), "f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41")
        self.assertIn("SignedHeaders=host;range;x-amz-content-sha256;x-amz-date,", sent["authorization"])
        self.assertEqual(sent["x-amz-date"], "20130524T000000Z")
        self.assertNotIn("host", sent)

    def test_put_of_a_key_that_needs_an_escape(self) -> None:
        body = b"Welcome to Amazon S3."
        sent = sigv4.sign(
            KEYS,
            "PUT",
            ENDPOINT,
            "/test$file.text",
            now=NOW,
            headers={"Date": "Fri, 24 May 2013 00:00:00 GMT", "x-amz-storage-class": "REDUCED_REDUNDANCY"},
            payload_hash=hashlib.sha256(body).hexdigest(),
        )
        self.assertEqual(signature_in(sent), "98ad721746da40c64f1a55b78f14c238d841ea1380cd77a1b5971af0ece108bd")

    def test_a_query_with_no_value(self) -> None:
        sent = sigv4.sign(KEYS, "GET", ENDPOINT, "/", now=NOW, query=[("lifecycle", "")])
        self.assertEqual(signature_in(sent), "fea454ca298b7da1c68078a5d1bdbfbbe0d65c699e0f91ac7a200a0136783543")

    def test_a_listing(self) -> None:
        sent = sigv4.sign(KEYS, "GET", ENDPOINT, "/", now=NOW, query=[("prefix", "J"), ("max-keys", "2")])
        self.assertEqual(signature_in(sent), "34b48302e7b5fa45bde8084f4b7868a86f0a534bc59db6670ed5711ef69dc6f7")

    def test_inner_spaces_of_a_value_are_one(self) -> None:
        one = sigv4.sign(KEYS, "GET", ENDPOINT, "/a", now=NOW, headers={"x-amz-meta-by": "anna  b"})
        other = sigv4.sign(KEYS, "GET", ENDPOINT, "/a", now=NOW, headers={"x-amz-meta-by": " anna b "})
        self.assertEqual(signature_in(one), signature_in(other))


class Urls(unittest.TestCase):
    def test_get(self) -> None:
        url = sigv4.presign(KEYS, "GET", ENDPOINT, "/test.txt", expires=86400, now=NOW)
        self.assertEqual(
            url,
            "https://examplebucket.s3.amazonaws.com/test.txt"
            "?X-Amz-Algorithm=AWS4-HMAC-SHA256"
            "&X-Amz-Credential=AKIAIOSFODNN7EXAMPLE%2F20130524%2Fus-east-1%2Fs3%2Faws4_request"
            "&X-Amz-Date=20130524T000000Z&X-Amz-Expires=86400&X-Amz-SignedHeaders=host"
            "&X-Amz-Signature=aeeed9bbccd4d02ee5c0109b86d86835f995330da4c265957d157751f604d404",
        )

    def test_signed_headers_are_named_and_change_the_signature(self) -> None:
        plain = sigv4.presign(KEYS, "PUT", ENDPOINT, "/a.usd", expires=300, now=NOW)
        held = sigv4.presign(KEYS, "PUT", ENDPOINT, "/a.usd", expires=300, now=NOW, headers={"If-Match": '"abc"'})
        other = sigv4.presign(KEYS, "PUT", ENDPOINT, "/a.usd", expires=300, now=NOW, headers={"If-Match": '"abd"'})
        query = dict(parse_qsl(urlsplit(held).query))
        self.assertEqual(query["X-Amz-SignedHeaders"], "host;if-match")
        signatures = {dict(parse_qsl(urlsplit(url).query))["X-Amz-Signature"] for url in (plain, held, other)}
        self.assertEqual(len(signatures), 3)

    def test_a_version_is_part_of_the_url(self) -> None:
        url = sigv4.presign(KEYS, "GET", ENDPOINT, "/a.usd", expires=300, now=NOW, query=[("versionId", "v 1")])
        self.assertIn("&versionId=v%201", url)

    def test_a_path_is_escaped_once(self) -> None:
        url = sigv4.presign(KEYS, "GET", "http://127.0.0.1:9000", "/show/My Crate/a+b.usd", expires=60, now=NOW)
        self.assertTrue(url.startswith("http://127.0.0.1:9000/show/My%20Crate/a%2Bb.usd?"), url)

    def test_how_long(self) -> None:
        for expires in (0, -1, sigv4.MAX_EXPIRES + 1):
            with self.assertRaises(ValueError):
                sigv4.presign(KEYS, "GET", ENDPOINT, "/a", expires=expires, now=NOW)


class Hosts(unittest.TestCase):
    def test_the_schemes_own_port_is_left_out(self) -> None:
        self.assertEqual(sigv4.host_of("https://store.studio.local:443"), "store.studio.local")
        self.assertEqual(sigv4.host_of("http://store.studio.local:80/"), "store.studio.local")
        self.assertEqual(sigv4.host_of("http://127.0.0.1:9000"), "127.0.0.1:9000")
        self.assertEqual(sigv4.host_of("https://Store.Studio.Local:9000"), "store.studio.local:9000")
        self.assertEqual(sigv4.host_of("http://[::1]:9000"), "[::1]:9000")

    def test_the_secret_isnt_in_a_keys_text(self) -> None:
        self.assertNotIn(KEYS.secret_key, repr(KEYS))


if __name__ == "__main__":
    unittest.main()
