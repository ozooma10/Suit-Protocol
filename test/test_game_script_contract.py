"""Check fixture commands against the native API before starting a private game."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PSC = ROOT / "dist/Scripts/Source/SuitProtocolNative.psc"
NATIVE = ROOT / "src/Papyrus.cpp"
FIXTURES = ROOT / "test/game"


class GameScriptContract(unittest.TestCase):
    def test_all_declared_natives_are_bound(self):
        declared = set(re.findall(r"\bFunction\s+(\w+)\s*\(", PSC.read_text(), re.I))
        bound = set(re.findall(r'BindNativeMethod\(kScript, "(\w+)"', NATIVE.read_text()))
        self.assertSetEqual(declared, bound)

    def test_fixture_native_calls_and_request_kinds(self):
        declared = {name.lower() for name in re.findall(r"\bFunction\s+(\w+)\s*\(", PSC.read_text(), re.I)}
        for path in sorted(FIXTURES.rglob("*")):
            if path.suffix.lower() not in {".ps1", ".psc"}:
                continue
            with self.subTest(path=path.relative_to(ROOT)):
                source = path.read_text(encoding="utf-8-sig")
                if path.suffix.lower() == ".ps1":
                    calls = re.findall(r'cgf\s+"SuitProtocolNative\.(\w+)"', source, re.I)
                    kinds = re.findall(r'cgf\s+"SuitProtocolNative\.RequestState"\s+(?:true|false)\s+(-?\d+)\b', source, re.I)
                else:
                    calls = re.findall(r"SuitProtocolNative\.(\w+)\s*\(", source, re.I)
                    kinds = re.findall(r"SuitProtocolNative\.RequestState\s*\([^,]+,\s*(-?\d+)\b", source, re.I)
                self.assertFalse({name.lower() for name in calls} - declared)
                self.assertFalse(set(kinds) - {"0", "1"})


if __name__ == "__main__":
    unittest.main()
