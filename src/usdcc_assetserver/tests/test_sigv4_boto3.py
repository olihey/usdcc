"""The signed URLs against the AWS SDK's, with no store (docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §3.4).

The trial of docs/in-progress/ASSET_SERVER.md §2.2 was made with boto3. For the same key, date and headers,
this package's URL has to carry the same signature as boto3's: then what was tried there holds
for what's sent from here. boto3 isn't installed with the server; without it these are skipped.
"""

import hashlib
import sys
import unittest
from datetime import UTC, datetime
from pathlib import Path
from urllib.parse import parse_qsl, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from usdcc_assetserver import sigv4
from usdcc_assetserver.store import NEW, Store, sha256_to_header

try:
    import boto3
    from botocore.config import Config
except ImportError:
    boto3 = None

KEYS = sigv4.Keys("AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY")
ENDPOINT = "http://127.0.0.1:9000"
KEY = "Props/My Crate/a+b (1) Größe.usd"


def query_of(url: str) -> dict[str, str]:
    return dict(parse_qsl(urlsplit(url).query))


@unittest.skipUnless(boto3, "boto3 isn't installed")
class AgainstBoto3(unittest.TestCase):
    def setUp(self) -> None:
        self.client = boto3.client(
            "s3",
            endpoint_url=ENDPOINT,
            region_name=KEYS.region,
            aws_access_key_id=KEYS.access_key,
            aws_secret_access_key=KEYS.secret_key,
            config=Config(signature_version="s3v4", s3={"addressing_style": "path"}),
        )

    def ours_at(self, theirs: str) -> Store:
        # The same second as boto3's URL was signed in.
        made = datetime.strptime(query_of(theirs)["X-Amz-Date"], "%Y%m%dT%H%M%SZ").replace(tzinfo=UTC)
        return Store(ENDPOINT, KEYS, clock=lambda: made)

    def assert_same(self, ours: str, theirs: str) -> None:
        self.assertEqual(urlsplit(ours).path, urlsplit(theirs).path)
        self.assertEqual(query_of(ours), query_of(theirs))

    def test_reading(self) -> None:
        theirs = self.client.generate_presigned_url("get_object", Params={"Bucket": "show", "Key": KEY}, ExpiresIn=300)
        self.assert_same(self.ours_at(theirs).sign_get("show", KEY), theirs)

    def test_reading_a_version(self) -> None:
        theirs = self.client.generate_presigned_url(
            "get_object", Params={"Bucket": "show", "Key": KEY, "VersionId": "23c2aa8b-1f0e"}, ExpiresIn=60
        )
        self.assert_same(self.ours_at(theirs).sign_get("show", KEY, version="23c2aa8b-1f0e", expires=60), theirs)

    def test_writing_with_a_hash_a_condition_and_a_user(self) -> None:
        digest = hashlib.sha256(b"#usda 1.0\n").hexdigest()
        for base, condition in ((NEW, {"IfNoneMatch": "*"}), ('"9f2c0a"', {"IfMatch": '"9f2c0a"'})):
            with self.subTest(base=base):
                theirs = self.client.generate_presigned_url(
                    "put_object",
                    Params={
                        "Bucket": "show",
                        "Key": KEY,
                        "ChecksumSHA256": sha256_to_header(digest),
                        "Metadata": {"by": "anna"},
                        **condition,
                    },
                    ExpiresIn=300,
                )
                upload = self.ours_at(theirs).sign_put("show", KEY, sha256=digest, base=base, by="anna")
                self.assert_same(upload.url, theirs)
                # And the headers a client is told to send are the ones boto3 signed.
                self.assertEqual(";".join(sorted([*upload.headers, "host"])), query_of(theirs)["X-Amz-SignedHeaders"])


if __name__ == "__main__":
    unittest.main()
