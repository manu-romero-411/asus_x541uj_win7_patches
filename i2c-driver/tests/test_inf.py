"""elan1200.inf, checked for the mistakes that kept v41 to v66 from installing,
and the settings, which live in two places.

SetupAPI says very little about a broken INF, and the one it said ("missing a
necessary entry") was an undefined %token% in AddService.
"""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).parent.parent
INF = ROOT / "driver" / "elan1200.inf"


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


class PadNodeTest(unittest.TestCase):
    """elan1200-pad.inf, the null driver of the ACPI node."""

    def test_null_driver(self):
        """A function driver without a name, and outside the class of mouclass.sys."""
        inf = parse((ROOT / "driver" / "elan1200-pad.inf").read_text(encoding="ascii"))
        self.assertEqual(inf["elanmfg.ntamd64.6.1"], [("%DEVICE%", "Pad_Install,ACPI\\ELAN1200")])
        self.assertEqual(inf["pad_install.nt.services"], [("AddService", ",0x00000002")])
        self.assertEqual(dict(inf["version"])["Class"], "System")

    def test_the_installer_can_remove_it(self):
        """elan1200.ps1 finds its packages by the name of the driver in the text."""
        text = (ROOT / "driver" / "elan1200-pad.inf").read_text(encoding="ascii")
        self.assertIn("elan1200.sys", dict(parse(text)["strings"])["DEVICE"])


class SettingsTest(unittest.TestCase):
    """The defaults are written twice: in the driver and in CONFIGURE.bat."""

    def test_both_tables_agree(self):
        """Same names, defaults and ranges, in the same order."""
        driver = re.findall(r'SETTING\(L"(\w+)",\s*\w+,\s*(\d+),\s*(\d+),\s*(\d+)\)',
                            (ROOT / "driver" / "settings.c").read_text(encoding="utf-8"))
        script = re.findall(r"\('(\w+)',\s*(\d+),\s*(\d+),\s*(\d+), '",
                            (ROOT / "release" / "elan1200.ps1").read_text(encoding="ascii"))
        self.assertEqual(len(driver), 21)
        self.assertEqual(driver, script)


if __name__ == "__main__":
    unittest.main()
