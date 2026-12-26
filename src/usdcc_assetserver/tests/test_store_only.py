"""What only a real store can show (docs/in-progress/ASSET_SERVER.md §2.2). Skipped without one (real_store.py)."""

from __future__ import annotations

import hashlib
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from real_store import STORE_URL, RealStore, needs_store, store_keys

from usdcc_assetserver.store import sha256_to_header

try:
    import boto3
    from botocore.config import Config
except ImportError:
    boto3 = None


@needs_store
class OnlyAStore(RealStore):
    async def test_events_wait_while_the_receiver_is_away(self) -> None:
        if not self.has_events:
            self.skipTest("no webhook of the store's is named")
        await self.stop_listening()
        names = [f"Away/{i}.usd" for i in range(4)]
        for name in names:
            await self.store.put_small(self.bucket, name, name.encode())
        self.assertEqual(self.own_events(), [])
        await self.listen()
        # The store tries again by its own clock: the trial saw them within ten seconds.
        events = await self.events_where(lambda event: event.key.startswith("Away/"), 4, seconds=60)
        self.assertEqual(sorted(event.key for event in events), names)

    @unittest.skipUnless(boto3, "boto3 isn't installed")
    async def test_the_store_takes_a_url_of_the_aws_sdks_as_it_takes_ours(self) -> None:
        # When this passes and the contract's uploads don't, the fault is in this package's signing.
        keys = store_keys()
        client = boto3.client(
            "s3",
            endpoint_url=STORE_URL,
            region_name=keys.region,
            aws_access_key_id=keys.access_key,
            aws_secret_access_key=keys.secret_key,
            config=Config(signature_version="s3v4", s3={"addressing_style": "path"}),
        )
        data = b"#usda 1.0\n"
        checksum = sha256_to_header(hashlib.sha256(data).hexdigest())
        url = client.generate_presigned_url(
            "put_object",
            Params={
                "Bucket": self.bucket,
                "Key": "Sdk/a.usd",
                "ChecksumSHA256": checksum,
                "IfNoneMatch": "*",
                "Metadata": {"by": "anna"},
            },
            ExpiresIn=300,
        )
        headers = {"x-amz-checksum-sha256": checksum, "if-none-match": "*", "x-amz-meta-by": "anna"}
        first = await self.plain.put(url, headers=headers, content=data)
        self.assertEqual(first.status_code, 200, first.text)
        self.assertEqual((await self.plain.put(url, headers=headers, content=data)).status_code, 412)
        without = {name: value for name, value in headers.items() if name != "if-none-match"}
        self.assertEqual((await self.plain.put(url, headers=without, content=data)).status_code, 403)


if __name__ == "__main__":
    unittest.main()
