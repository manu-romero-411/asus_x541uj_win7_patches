"""elan1200.inf, checked for the mistakes that kept v41 to v66 from installing.

SetupAPI says very little about a broken INF, and the one it said ("missing a
necessary entry") was an undefined %token% in AddService.
"""

import re
import unittest
from pathlib import Path

INF = Path(__file__).parent.parent / "driver" / "elan1200.inf"


def parse(text):
    """{section: [(key, value), ...]}, without comments."""
    sections, current = {}, None
    for line in text.splitlines():
        line = line.split(";", 1)[0].strip()
        if line.startswith("["):
            current = sections.setdefault(line.strip("[]").lower(), [])
        elif line:
            key, _, value = line.partition("=")
            current.append((key.strip(), value.strip()))
    return sections


class InfTest(unittest.TestCase):
    """What a function driver package needs."""

    def setUp(self):
        self.text = INF.read_text(encoding="ascii")
        self.inf = parse(self.text)

    def test_every_token_is_defined(self):
        """%TOKEN% without an entry in [Strings] is taken literally."""
        code = "\n".join(line.split(";", 1)[0] for line in self.text.splitlines())
        used = {token.lower() for token in re.findall(r"%([A-Za-z_]\w*)%", code)}
        self.assertEqual(used - {key.lower() for key, _ in self.inf["strings"]}, set())

    def test_there_is_a_function_driver(self):
        """AddService with SPSVCINST_ASSOCSERVICE, in the right section."""
        [(_, value)] = self.inf["elan1200_install.nt.services"]
        name, flags, section = value.split(",")
        self.assertEqual((name, int(flags, 16)), ("elan1200", 2))
        self.assertIn(section.lower(), self.inf)

    def test_every_file_has_a_source(self):
        """CopyFiles needs [SourceDisksFiles], and that needs a disk."""
        copied = {key for key, _ in self.inf["elan1200_files"]}
        self.assertEqual(copied, {key for key, _ in self.inf["sourcedisksfiles"]})
        disks = {key for key, _ in self.inf["sourcedisksnames"]}
        self.assertTrue({value for _, value in self.inf["sourcedisksfiles"]} <= disks)

    def test_class_is_mouse(self):
        """The class is what puts mouclass.sys on top of the driver."""
        version = dict(self.inf["version"])
        self.assertEqual(version["Class"], "Mouse")
        self.assertEqual(version["ClassGuid"], "{4D36E96F-E325-11CE-BFC1-08002BE10318}")

    def test_only_for_this_laptop(self):
        """8086:9D61 alone would match half the laptops of 2016."""
        [(_, value)] = self.inf["elanmfg.ntamd64.6.1"]
        self.assertTrue(value.endswith("SUBSYS_18D01043"))


if __name__ == "__main__":
    unittest.main()
