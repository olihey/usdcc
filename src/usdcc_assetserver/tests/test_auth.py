"""Logins: the users file, tokens, and what a user may do where."""

from __future__ import annotations

import json
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from usdcc_assetserver.auth import RIGHTS, TOKEN_PREFIX, BadUsers, User, Users, digest


class Rights(unittest.TestCase):
    def test_what_a_user_may(self) -> None:
        anna = User("anna", {"show": frozenset({"read", "write"}), "*": frozenset({"read"})})
        self.assertTrue(anna.may("show", "write"))
        self.assertTrue(anna.may("other", "read"))
        self.assertFalse(anna.may("other", "write"))
        self.assertEqual(User("root", {"show": frozenset({"admin"})}).rights("show"), frozenset(RIGHTS))
        self.assertEqual(User("nobody").rights("show"), frozenset())


class TheFile(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "state" / "users.json"
        self.users = Users(self.path)

    def test_a_token_is_shown_once_and_only_its_hash_is_kept(self) -> None:
        self.assertEqual(self.users.all(), [])
        self.assertIsNone(self.users.find("anything"))
        token = self.users.add("anna", "show", ["read"])
        self.assertTrue(token.startswith(TOKEN_PREFIX) and len(token) > 40, token)
        text = self.path.read_text(encoding="utf-8")
        self.assertNotIn(token, text)
        self.assertIn(digest(token), text)
        if os.name == "posix":
            self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o600)
        anna = self.users.find(token)
        self.assertEqual((anna.name, anna.rights("show"), anna.tokens), ("anna", frozenset({"read"}), 1))
        self.assertIsNone(self.users.find(token + "x"))
        self.assertIsNone(self.users.find(""))

    def test_a_second_token_and_other_rights(self) -> None:
        first = self.users.add("anna", "show", ["read"])
        second = self.users.add("anna", "show", ["write", "read"])
        third = self.users.add("anna")
        self.assertEqual(len({first, second, third}), 3)
        for token in (first, second, third):
            self.assertEqual(self.users.find(token).rights("show"), frozenset({"read", "write"}))
        self.users.add("ben", "*", ["admin"])
        self.assertEqual([(user.name, user.tokens) for user in self.users.all()], [("anna", 3), ("ben", 1)])

    def test_a_user_removed_has_no_token_left(self) -> None:
        token = self.users.add("anna", "show", ["read"])
        self.assertTrue(self.users.remove("anna"))
        self.assertFalse(self.users.remove("anna"))
        self.assertIsNone(self.users.find(token))

    def test_a_change_by_another_process_is_seen(self) -> None:
        serving = Users(self.path)
        self.assertIsNone(serving.find("nothing yet"))
        token = self.users.add("anna", "show", ["read"])
        self.assertEqual(serving.find(token).name, "anna")
        self.users.remove("anna")
        self.assertIsNone(serving.find(token))
        token = self.users.add("anna", "show", ["read"])
        self.path.unlink()
        self.assertIsNone(serving.find(token))

    def test_what_cant_be_added(self) -> None:
        for name in ("", "an na", "-anna", "a" * 65, "anna\n"):
            with self.assertRaises(BadUsers, msg=name):
                self.users.add(name, "show", ["read"])
        with self.assertRaises(BadUsers) as raised:
            self.users.add("anna", "show", ["read", "fly"])
        self.assertIn("'fly'", str(raised.exception))
        with self.assertRaises(BadUsers):
            self.users.add("anna", "", ["read"])
        self.assertFalse(self.path.exists())

    def test_a_file_that_isnt_one(self) -> None:
        self.path.parent.mkdir(parents=True)
        for text in ("", "[]", "{}", json.dumps({"format": "usdcc-assetserver-users", "users": {"a": {}}})):
            self.path.write_text(text, encoding="utf-8")
            with self.assertRaises(BadUsers, msg=text):
                Users(self.path).all()
            with self.assertRaises(BadUsers, msg=text):
                Users(self.path).add("anna", "show", ["read"])
            self.assertEqual(self.path.read_text(encoding="utf-8"), text)


if __name__ == "__main__":
    unittest.main()
