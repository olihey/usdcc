"""The index: folders counted, pages by name, events in the store's order, a scan beside events."""

from __future__ import annotations

import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from usdcc_assetserver.index import File
from usdcc_assetserver.index.sqlite import SqliteIndex, _later


def file(path: str, etag: str = '"a"', size: int = 1, library: str = "show") -> File:
    return File(library, path, size, 1000.0, etag, "v1", "")


class Folders(unittest.TestCase):
    def setUp(self) -> None:
        self.index = SqliteIndex(":memory:")
        self.addCleanup(self.index.close)

    def test_a_folder_is_there_while_a_file_is_under_it(self) -> None:
        self.assertEqual((self.index.folder("show", "").under, self.index.folder("show", "Props")), (0, None))
        self.index.put(file("Props/Crate/Crate.usd"))
        self.index.put(file("Props/Crate/textures/wood.png"))
        self.index.put(file("Props/Barrel/Barrel.usd"))
        counts = {
            path: self.index.folder("show", path) for path in ("", "Props", "Props/Crate", "Props/Crate/textures")
        }
        expected = {"": (0, 3), "Props": (0, 3), "Props/Crate": (1, 2), "Props/Crate/textures": (1, 1)}
        self.assertEqual({path: (f.direct, f.under) for path, f in counts.items()}, expected)
        # Written again, it's one file still.
        self.index.put(file("Props/Crate/Crate.usd", '"b"', 7))
        self.assertEqual(self.index.folder("show", "Props/Crate").under, 2)
        self.assertEqual((self.index.get("show", "Props/Crate/Crate.usd").etag, self.index.count("show")), ('"b"', 3))

        self.index.remove("show", "Props/Crate/textures/wood.png")
        self.assertIsNone(self.index.folder("show", "Props/Crate/textures"))
        self.assertEqual(self.index.folder("show", "Props/Crate").under, 1)
        self.index.remove("show", "Props/Crate/textures/wood.png")
        self.assertEqual(self.index.folder("show", "Props").under, 2)
        self.index.remove("show", "Props/Crate/Crate.usd")
        self.index.remove("show", "Props/Barrel/Barrel.usd")
        self.assertIsNone(self.index.folder("show", "Props"))
        self.assertEqual((self.index.folder("show", "").under, self.index.count("show")), (0, 0))

    def test_a_library_knows_nothing_of_another(self) -> None:
        self.index.put(file("a.usd"))
        self.index.put(file("a.usd", library="other"))
        self.index.remove("other", "a.usd")
        self.assertIsNotNone(self.index.get("show", "a.usd"))
        self.assertEqual(self.index.page("other", "")[0], [])

    def test_pages_are_by_name_with_no_gap_and_nothing_twice(self) -> None:
        names = [f"f{i:03}.usd" for i in range(23)] + ["Zebra.usd", "ähnlich.usd", "a"]
        for name in names:
            self.index.put(file(f"Big/{name}"))
        # A file and a folder of one name, as the store allows; and a folder that's hidden.
        for path in ("Big/a/inside.usd", "Big/sub/x.usd", "Big/.asset_info/assets.json"):
            self.index.put(file(path))
        expected = sorted(
            [(name, False) for name in names] + [("a", True), ("sub", True)], key=lambda e: (e[0].encode(), not e[1])
        )
        for limit in (1, 4, 26, 27, 28, 1000):
            seen, after, pages = [], "", 0
            while True:
                entries, after = self.index.page("show", "Big", after=after, limit=limit)
                seen += [(entry.name, entry.folder) for entry in entries]
                pages += 1
                if not after:
                    break
            self.assertEqual(seen, expected, limit)
            self.assertEqual(pages, -(-len(expected) // limit), limit)
        shown = [entry.name for entry in self.index.page("show", "Big", hidden=True)[0] if entry.folder]
        self.assertEqual(shown, [".asset_info", "a", "sub"])
        with self.assertRaises(ValueError):
            self.index.page("show", "Big", after="x")

    def test_everything_below_a_folder(self) -> None:
        for path in ("Props/Crate/Crate.usd", "Props/Crate/textures/wood.png", "Props/Crate2/x.usd", "Props/Cr.usd"):
            self.index.put(file(path))
        below = self.index.below("show", "Props/Crate", most=10)
        self.assertEqual([f.path for f in below], ["Props/Crate/Crate.usd", "Props/Crate/textures/wood.png"])
        self.assertEqual(len(self.index.below("show", "", most=4)), 4)
        self.assertIsNone(self.index.below("show", "", most=3))
        self.assertEqual(self.index.below("show", "Nothing", most=3), [])


class Events(unittest.TestCase):
    def setUp(self) -> None:
        self.index = SqliteIndex(":memory:")
        self.addCleanup(self.index.close)

    def test_sequencers_are_numbers_in_hex(self) -> None:
        self.assertTrue(_later("18F0301526A30BB6", "18F030152362F130"))
        self.assertTrue(_later("100", "FF"))
        self.assertTrue(_later("0a1b", "A1A"))
        self.assertFalse(_later("18F030152362F130", "18F030152362F130"))

    def test_an_event_twice_or_late_does_nothing(self) -> None:
        self.assertTrue(self.index.put(file("a.usd", '"1"'), sequencer="0A", now=10))
        self.assertFalse(self.index.put(file("a.usd", '"1"'), sequencer="0A", now=11))
        self.assertTrue(self.index.put(file("a.usd", '"3"'), sequencer="0C", now=12))
        # The write between the two, arriving after both.
        self.assertFalse(self.index.put(file("a.usd", '"2"'), sequencer="0B", now=13))
        self.assertEqual(self.index.get("show", "a.usd").etag, '"3"')
        # And a delete older than what's known.
        self.assertFalse(self.index.remove("show", "a.usd", sequencer="0B", now=14))
        self.assertTrue(self.index.remove("show", "a.usd", sequencer="0D", now=15))
        # A write from before the delete doesn't bring the file back.
        self.assertFalse(self.index.put(file("a.usd", '"3"'), sequencer="0C", now=16))
        self.assertIsNone(self.index.get("show", "a.usd"))
        # Once forgotten, it would.
        self.index.forget_events(before=100)
        self.assertTrue(self.index.put(file("a.usd", '"3"'), sequencer="0C", now=101))

    def test_a_hash_learned_later_is_kept_for_that_content_only(self) -> None:
        self.index.put(file("a.usd", '"1"'))
        self.index.fill_sha256("show", "a.usd", '"other"', "f" * 64)
        self.assertEqual(self.index.get("show", "a.usd").sha256, "")
        self.index.fill_sha256("show", "a.usd", '"1"', "f" * 64)
        self.assertEqual(self.index.get("show", "a.usd").sha256, "f" * 64)


class Scans(unittest.TestCase):
    def setUp(self) -> None:
        self.index = SqliteIndex(":memory:")
        self.addCleanup(self.index.close)

    def test_a_scan_adds_changes_and_removes(self) -> None:
        self.assertEqual(self.index.scanned("show"), 0)
        self.index.put(File("show", "same.usd", 1, 5.0, '"s"', "v7", "f" * 64), sequencer="01", now=5)
        self.index.put(file("changed.usd", '"old"'), sequencer="01", now=5)
        self.index.put(file("gone/deep/x.usd"), sequencer="01", now=5)
        self.index.put(file("kept.usd", library="other"), sequencer="01", now=5)
        scan = self.index.begin_scan("show", now=100)
        listed = [file("same.usd", '"s"'), file("changed.usd", '"new"', 9), file("new/y.usd")]
        self.assertEqual(self.index.scan_page("show", scan, listed[:2]), (0, 1))
        self.assertEqual(self.index.scan_page("show", scan, listed[2:]), (1, 0))
        self.assertEqual(self.index.end_scan("show", scan, now=101), 1)
        self.assertEqual(self.index.scanned("show"), 101)
        self.assertEqual(
            [f.path for f in self.index.below("show", "", most=10)], ["changed.usd", "new/y.usd", "same.usd"]
        )
        self.assertIsNone(self.index.folder("show", "gone"))
        # The same content keeps what an event said of it; changed content doesn't.
        same, changed = self.index.get("show", "same.usd"), self.index.get("show", "changed.usd")
        self.assertEqual((same.version, same.sha256, same.time), ("v7", "f" * 64, 5.0))
        self.assertEqual((changed.size, changed.etag), (9, '"new"'))
        self.assertIsNotNone(self.index.get("other", "kept.usd"))

    def test_an_event_during_a_scan_knows_better_than_the_listing(self) -> None:
        self.index.put(file("deleted.usd"), sequencer="01", now=5)
        self.index.put(file("rewritten.usd", '"old"'), sequencer="01", now=5)
        scan = self.index.begin_scan("show", now=100)
        # Three events while the store's listing, taken a moment before, is on its way.
        self.index.remove("show", "deleted.usd", sequencer="02", now=100.5)
        self.index.put(file("rewritten.usd", '"new"'), sequencer="02", now=100.5)
        self.index.put(file("written.usd"), sequencer="02", now=100.5)
        self.index.scan_page("show", scan, [file("deleted.usd"), file("rewritten.usd", '"old"')])
        self.assertEqual(self.index.end_scan("show", scan, now=101), 0)
        self.assertIsNone(self.index.get("show", "deleted.usd"))
        self.assertEqual(self.index.count("show"), 2)
        self.assertEqual(self.index.get("show", "rewritten.usd").etag, '"new"')
        self.assertIsNotNone(self.index.get("show", "written.usd"))

    def test_an_event_in_the_same_moment_the_scan_began(self) -> None:
        # A clock has moments: on Windows, some fifteen milliseconds each.
        self.index.put(file("just-written.usd"), sequencer="01", now=100)
        scan = self.index.begin_scan("show", now=100)
        self.index.scan_page("show", scan, [file("just-written.usd")])
        self.assertEqual(self.index.end_scan("show", scan, now=100), 0)
        self.assertIsNotNone(self.index.get("show", "just-written.usd"))
        # And one whose file the listing didn't have yet.
        self.index.put(file("too-new-for-the-listing.usd"), sequencer="01", now=200)
        scan = self.index.begin_scan("show", now=200)
        self.index.scan_page("show", scan, [file("just-written.usd")])
        self.assertEqual(self.index.end_scan("show", scan, now=200), 0)
        self.assertEqual(self.index.count("show"), 2)


class TheFile(unittest.TestCase):
    def test_it_is_kept_and_one_of_another_schema_is_emptied(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "index.sqlite"
            index = SqliteIndex(path)
            index.put(file("a.usd"))
            scan = index.begin_scan("show", now=1)
            index.scan_page("show", scan, [file("a.usd")])
            index.end_scan("show", scan, now=2)
            index.close()

            index = SqliteIndex(path)
            self.assertEqual((index.count("show"), index.scanned("show")), (1, 2))
            # Another process, as `usdcc-assetserver scan` is, numbers its scan after this one's.
            self.assertEqual(index.begin_scan("show", now=3), scan + 1)
            index.close()

            with sqlite3.connect(path) as changed:
                changed.execute("UPDATE state SET value = '0' WHERE name = 'schema'")
            changed.close()
            index = SqliteIndex(path)
            self.assertEqual((index.count("show"), index.scanned("show")), (0, 0))
            index.close()


if __name__ == "__main__":
    unittest.main()
