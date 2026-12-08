import os
import stat
import tempfile
import unittest
import xml.etree.ElementTree as ET

import ciscodir


def entries(xml):
    """[(Name, Telephone)] of a directory, parsed as the phone would."""
    root = ET.fromstring(xml)
    assert root.tag == "CiscoIPPhoneDirectory"
    return [(e.findtext("Name"), e.findtext("Telephone")) for e in root.findall("DirectoryEntry")]


PEERS = ("sip:alice@203.0.113.5:5080 alice\n"
         "sip:bob@203.0.113.5:5080 bob\n")


class Directory(unittest.TestCase):
    def test_none(self):
        xml = ciscodir.directory("")
        self.assertEqual(entries(xml), [])
        self.assertTrue(xml.startswith("<?xml"))

    def test_one(self):
        self.assertEqual(entries(ciscodir.directory("sip:bob@203.0.113.5:5080 bob\n")),
                         [("bob", "bob")])

    def test_the_list_order_is_kept(self):
        self.assertEqual(entries(ciscodir.directory(PEERS)),
                         [("alice", "alice"), ("bob", "bob")])

    def test_a_device_name_is_shown_and_the_user_is_dialled(self):
        text = "sip:00000000cbc8edf5@203.0.113.5:5080 Pi desk phone\n"
        self.assertEqual(entries(ciscodir.directory(text)),
                         [("Pi desk phone", "00000000cbc8edf5")])

    def test_no_address_is_published(self):
        xml = ciscodir.directory(PEERS)
        self.assertNotIn("203.0.113.5", xml)
        self.assertNotIn("5080", xml)

    def test_special_characters_are_escaped_and_come_back_unchanged(self):
        name = 'Tom & "Jerry" <b>\'s phone'
        text = "sip:tom@203.0.113.5:5080 %s\n" % name
        self.assertEqual(entries(ciscodir.directory(text)), [(name, "tom")])

    def test_control_characters_are_dropped(self):
        text = "sip:tom@203.0.113.5:5080 To\x00m\x07 \x1bx\n"
        (name, user), = entries(ciscodir.directory(text))
        self.assertEqual((name, user), ("Tom x", "tom"))

    def test_non_ascii_names_survive(self):
        text = "sip:ana@203.0.113.5:5080 Ana María\n"
        self.assertEqual(entries(ciscodir.directory(text)), [("Ana María", "ana")])

    def test_a_user_without_a_name_shows_the_user(self):
        self.assertEqual(entries(ciscodir.directory("sip:bob@203.0.113.5:5080\n")),
                         [("bob", "bob")])

    def test_the_phone_itself_is_left_out(self):
        self.assertEqual(entries(ciscodir.directory(PEERS, exclude={"alice"})),
                         [("bob", "bob")])

    def test_everyone_excluded_gives_an_empty_directory(self):
        self.assertEqual(entries(ciscodir.directory(PEERS, exclude={"alice", "bob"})), [])

    def test_a_user_is_listed_once(self):
        text = PEERS + "sip:bob@203.0.113.5:5080 Bob again\n"
        self.assertEqual(entries(ciscodir.directory(text)),
                         [("alice", "alice"), ("bob", "bob")])

    def test_bad_lines_are_skipped_and_good_ones_kept(self):
        text = ("garbage\n\n"
                "sip:bad user@203.0.113.5:5080 x\n"        # a space in the user
                "sip:<script>@203.0.113.5:5080 x\n"          # not a user name
                "http://example.com/ x\n"
                + PEERS)
        self.assertEqual(entries(ciscodir.directory(text)),
                         [("alice", "alice"), ("bob", "bob")])

    def test_an_error_page_gives_an_empty_directory(self):
        page = "<html><body><h1>502 Bad Gateway</h1></body></html>\n"
        self.assertEqual(entries(ciscodir.directory(page)), [])

    def test_binary_input_gives_an_empty_directory(self):
        self.assertEqual(entries(ciscodir.directory("\x00\x01\x02\xff" * 50)), [])

    def test_not_text_gives_an_empty_directory(self):
        self.assertEqual(entries(ciscodir.directory(None)), [])

    def test_at_most_one_page_of_entries(self):
        text = "".join("sip:u%03d@203.0.113.5:5080 user %03d\n" % (i, i) for i in range(100))
        listed = entries(ciscodir.directory(text))
        self.assertEqual(len(listed), ciscodir.LIMIT)
        self.assertEqual(listed[0], ("user 000", "u000"))

    def test_a_long_name_is_cut(self):
        text = "sip:bob@203.0.113.5:5080 %s\n" % ("x" * 500)
        (name, _), = entries(ciscodir.directory(text))
        self.assertEqual(len(name), ciscodir.NAME_LIMIT)

    def test_it_is_always_well_formed(self):
        for text in ("", PEERS, "<<<>>>&&&", "sip:a@b:1 \"'<>&\n", "x"):
            ET.fromstring(ciscodir.directory(text))


class Files(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.src = os.path.join(self.dir.name, "peers.txt")
        self.dest = os.path.join(self.dir.name, "users.xml")

    def tearDown(self):
        self.dir.cleanup()

    def read(self):
        with open(self.dest, encoding="utf-8") as f:
            return f.read()

    def test_the_file_is_written_readable_by_the_web_server(self):
        with open(self.src, "w") as f:
            f.write(PEERS)
        self.assertTrue(ciscodir.update(self.src, self.dest))
        self.assertEqual(entries(self.read()), [("alice", "alice"), ("bob", "bob")])
        self.assertEqual(stat.S_IMODE(os.stat(self.dest).st_mode), 0o644)

    def test_a_missing_list_empties_the_directory_and_says_so(self):
        with open(self.dest, "w") as f:
            f.write("stale")
        self.assertFalse(ciscodir.update(os.path.join(self.dir.name, "none.txt"), self.dest))
        self.assertEqual(entries(self.read()), [])

    def test_an_unreadable_list_empties_the_directory(self):
        with open(self.src, "wb") as f:
            f.write(b"\xff\xfe\x00bad")
        self.assertFalse(ciscodir.update(self.src, self.dest))
        self.assertEqual(entries(self.read()), [])

    def test_no_temporary_file_is_left(self):
        with open(self.src, "w") as f:
            f.write(PEERS)
        ciscodir.update(self.src, self.dest)
        self.assertEqual(sorted(os.listdir(self.dir.name)), ["peers.txt", "users.xml"])

    def test_the_phone_is_left_out(self):
        with open(self.src, "w") as f:
            f.write(PEERS)
        ciscodir.update(self.src, self.dest, exclude={"bob"})
        self.assertEqual(entries(self.read()), [("alice", "alice")])


class Menu(unittest.TestCase):
    URL = "http://in-media.example/cisco/users.xml"

    def test_one_item_that_points_at_the_list(self):
        root = ET.fromstring(ciscodir.menu(self.URL))
        self.assertEqual(root.tag, "CiscoIPPhoneMenu")
        items = [(i.findtext("Name"), i.findtext("URL")) for i in root.findall("MenuItem")]
        self.assertEqual(items, [("Registered users", self.URL)])

    def test_the_address_is_escaped_and_comes_back_unchanged(self):
        url = "http://h.example/cisco/users.xml?a=1&b=2"
        root = ET.fromstring(ciscodir.menu(url))
        self.assertEqual(root.find("MenuItem").findtext("URL"), url)

    def test_only_a_web_address_is_accepted(self):
        for bad in ("", "javascript:alert(1)", "ftp://h/x", "http://", "users.xml",
                    "http://h/x\n<y/>", "http://h/ x", None):
            with self.assertRaises(ValueError, msg=repr(bad)):
                ciscodir.menu(bad)

    def test_the_menu_file_is_written_like_the_list(self):
        with tempfile.TemporaryDirectory() as d:
            dest = os.path.join(d, "directory.xml")
            ciscodir.write_menu(dest, self.URL)
            self.assertEqual(stat.S_IMODE(os.stat(dest).st_mode), 0o644)
            with open(dest, encoding="utf-8") as f:
                self.assertEqual(ET.fromstring(f.read()).tag, "CiscoIPPhoneMenu")
            self.assertEqual(os.listdir(d), ["directory.xml"])


if __name__ == "__main__":
    unittest.main()
