"""Tests for contrib/speech/voice_package.py, with an invented voice of some bytes. Needs nothing but Python."""

import contextlib
import hashlib
import io
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest
import wave

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "contrib" / "speech"))
sys.dont_write_bytecode = True

import voice_package  # noqa: E402

PUBLIC = "* URL: https://example.org/tiny\n* License: public domain\n"


class TestVoicePackage(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = pathlib.Path(folder.name)
        self.out = self.folder / "out"
        self.voice = self.folder / "in" / "en_GB-tiny_voice-low.onnx"
        self.voice.parent.mkdir()
        self.voice.write_bytes(b"\x08 no real model")
        self.settings = {
            "audio": {"sample_rate": 16000, "quality": "low"},
            "language": {"code": "en_GB"},
            "speaker_id_map": {"p1": 0},
        }
        self.write_card(PUBLIC)

    def write_card(self, card):
        (self.voice.parent / "MODEL_CARD").write_text(card, encoding="utf-8")
        self.voice.with_name(self.voice.name + ".json").write_text(json.dumps(self.settings), encoding="utf-8")

    def run_tool(self, *arguments):
        """:return: whether it has worked, and what it has written"""
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = voice_package.main([str(argument) for argument in arguments])
        return code == 0, output.getvalue()

    def package(self, *more):
        return self.run_tool("package", self.voice, self.out, "--author", "Nobody", *more)

    def refuses(self, reason, *more):
        is_good, text = self.package(*more)
        self.assertFalse(is_good)
        self.assertIn(reason, text)
        self.assertFalse(list(self.out.glob("*")), "nothing is left")

    def write_sample(self, rate=16000, seconds=1, width=2):
        path = self.folder / "sample.wav"
        with wave.open(str(path), "wb") as sound:
            sound.setnchannels(1)
            sound.setsampwidth(width)
            sound.setframerate(rate)
            sound.writeframes(bytes(rate * seconds * width))
        return path

    def test_makes_package(self):
        self.assertEqual(self.package("--build", 4, "--sample", self.write_sample())[0], True)
        folder = self.out / "en_GB-tiny_voice-low-4"
        names = {"manifest.json", "voice.onnx", "voice.onnx.json", "LICENSE", "MODEL_CARD", "sample.wav"}
        self.assertEqual({path.name for path in folder.iterdir()}, names)
        manifest = json.loads((folder / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["voice"], "en_GB-tiny_voice-low")
        self.assertEqual(manifest["build"], 4)
        self.assertEqual(manifest["name"], "Tiny Voice")
        self.assertEqual(manifest["quality"], "low")
        self.assertEqual(manifest["licence"], {"name": "Public domain"})
        self.assertEqual(manifest["source"], "https://example.org/tiny")
        self.assertEqual({file["name"] for file in manifest["files"]}, names - {"manifest.json"})
        for file in manifest["files"]:
            data = (folder / file["name"]).read_bytes()
            self.assertEqual((file["size"], file["sha256"]), (len(data), hashlib.sha256(data).hexdigest()))
        self.assertIn("Made by: Nobody", (folder / "LICENSE").read_text(encoding="utf-8"))
        self.assertFalse(self.package("--build", 4)[0], "a build isn't written twice")

    def test_clear_licences(self):
        for said, name in {
            "public domain": "Public domain",
            "CC0": "CC0-1.0",
            "https://creativecommons.org/licenses/by/4.0/": "CC-BY-4.0",
            "https://creativecommons.org/licenses/by-sa/4.0/deed.en": "CC-BY-SA-4.0",
            "CC-BY-SA 4.0 International": "CC-BY-SA-4.0",
            "CC BY 4.0": "CC-BY-4.0",
            "Apache 2.0": "Apache-2.0",
            "MIT License": "MIT",
        }.items():
            self.assertEqual(voice_package.licence_of(f"# Card\n\n* License: {said}\n"), name, said)

    def test_refuses_licences(self):
        for card in (
            "",
            "# Card\n\nNothing about it",
            "* License:\n* URL: https://example.org",
            "* License: See URL",
            "* License: Unknown",
            "* License: CC BY",
            "* License: CC BY-NC-SA 4.0",
            "* License: https://creativecommons.org/licenses/by-nc/4.0/",
            "* License: https://creativecommons.org/licenses/by-nd/4.0/",
            "* License: https://example.org/creativecommons.org/licenses/by/4.0/",
            "* License: All rights reserved",
            "* License: CC BY 4.0\n\nNot licensed for commercial use.",
            "* License: MIT\n\nOnly for non-commercial projects",
            "* License: MIT\n* License: See URL",
            "* License: MIT\n* License: CC BY 4.0",
        ):
            self.write_card(card)
            self.refuses("licence")

    def test_card_of_another_voice(self):
        """All cards have the same name, so they are easily mixed up"""
        heading = "# Model card for {}\n\n* Language: {} (English)\n" + PUBLIC
        self.write_card(heading.format("tiny_voice (low)", "en_GB"))
        self.assertTrue(self.package()[0])
        shutil.rmtree(self.out)
        for name, language in (("other (low)", "en_GB"), ("tiny_voice (high)", "en_GB"), ("tiny_voice (low)", "en_US")):
            self.write_card(heading.format(name, language))
            self.refuses("another voice")
        self.write_card(PUBLIC)
        self.voice.with_name("en_GB-other-low.onnx").write_bytes(b"\x08")
        self.refuses("which of the voices")

    def test_settings(self):
        """What Navit would only find out after the download"""

        def settings(change):
            self.settings = {
                "audio": {"sample_rate": 22050, "quality": "low"},
                "espeak": {"voice": "en-gb-x-rp"},
                "language": {"code": "en_GB"},
                "phoneme_type": "espeak",
                "inference": {"noise_scale": 0.667, "length_scale": 1, "noise_w": 0.8},
            }
            self.settings.update(change)
            self.write_card(PUBLIC)

        for field, change in (
            ("audio.sample_rate", {"audio": {}}),
            ("audio.sample_rate", {"audio": {"sample_rate": 22050.5}}),
            ("audio.sample_rate", {"audio": {"sample_rate": True}}),
            ("audio", {"audio": 3}),
            ("language", {"language": "en_GB"}),
            ("language.code", {"language": {"code": "../x"}}),
            ("espeak.voice", {"espeak": {"voice": "../x"}}),
            ("espeak.voice", {"espeak": {}}),
            ("phoneme_type", {"phoneme_type": "--x"}),
            ("inference.length_scale", {"inference": {"length_scale": 0}}),
            ("inference.noise_w", {"inference": {"noise_w": "1"}}),
            ("damaged", {"x": [[[[[[[[1]]]]]]]]}),
            ("damaged", {"x": float("nan")}),
        ):
            settings(change)
            self.refuses(field)
        # this is only for the user, so an unknown one doesn't matter
        for quality in ("my-voice2", 7):
            settings({"audio": {"sample_rate": 22050, "quality": quality}})
            self.assertTrue(self.package("--build", 1 if quality == 7 else 2)[0])
        settings({})
        self.refuses_version()

    def refuses_version(self):
        self.assertIn("version", self.package("--build", 9, "--min-navit", "new")[1])

    def test_text_of_licence(self):
        self.write_card(PUBLIC.replace("public domain", "MIT"))
        self.refuses("--licence-text")
        text = self.folder / "text"
        text.write_text("Permission is hereby granted", encoding="utf-8")
        self.assertTrue(self.package("--licence-text", text)[0])
        self.assertIn(
            "Permission is hereby granted", (self.out / "en_GB-tiny_voice-low-1" / "LICENSE").read_text("utf-8")
        )

    def test_speaker(self):
        self.refuses("no speaker", "--speaker", "p2")
        self.refuses("no speaker", "--speaker", "../p1")
        self.assertTrue(self.package("--speaker", "p1")[0])
        manifest = json.loads((self.out / "en_GB-tiny_voice-low-p1-1" / "manifest.json").read_text("utf-8"))
        self.assertEqual(manifest["speaker"], "p1")

    def test_refuses_other_files(self):
        self.refuses("--id", "--id", "en_GB-../x")
        self.refuses("--id", "--id", "de_DE-tiny-low")
        self.refuses("sample", "--sample", self.write_sample(seconds=31))
        self.refuses("sample", "--sample", self.write_sample(width=1))
        self.refuses("sample", "--sample", self.voice)
        self.refuses("address", "--source", "file:///x")
        self.settings["language"]["code"] = "de_DE"
        self.write_card(PUBLIC)
        self.refuses("settings are for de_DE")
        self.voice.write_bytes(b"MZ")
        self.settings["language"]["code"] = "en_GB"
        self.write_card(PUBLIC)
        self.refuses("ONNX")
        self.voice.with_name(self.voice.name + ".json").unlink()
        self.refuses("can't read")

    def make_list(self, *more):
        return self.run_tool("list", self.out, "--maker", "Example", *more)

    def read_list(self):
        return json.loads((self.out / "voices.json").read_text(encoding="utf-8"))

    def test_list(self):
        self.out.mkdir()
        self.assertFalse(self.make_list()[0], "there is nothing")
        for build in (1, 10, 2):
            self.assertTrue(self.package("--build", build, "--sample", self.write_sample())[0])
        self.assertTrue(self.make_list()[0])
        content = self.read_list()
        self.assertEqual((content["format"], content["number"], content["maker"]), ("navit-voices", 1, "Example"))
        (voice,) = content["voices"]
        self.assertEqual(voice["build"], 10)
        self.assertEqual(voice["manifest"]["url"], "en_GB-tiny_voice-low-10/manifest.json")
        data = (self.out / voice["manifest"]["url"]).read_bytes()
        self.assertEqual(voice["manifest"]["sha256"], hashlib.sha256(data).hexdigest())
        self.assertEqual(voice["sample"]["url"], "en_GB-tiny_voice-low-10/sample.wav")
        self.assertEqual(voice["download"], sum(file["size"] for file in json.loads(data)["files"]))

        self.assertTrue(self.make_list()[0])
        self.assertEqual(self.read_list()["number"], 2)
        self.assertFalse(self.make_list("--number", 2)[0], "Navit would refuse it")

    def test_list_refuses_changed_package(self):
        self.assertTrue(self.package()[0])
        folder = self.out / "en_GB-tiny_voice-low-1"
        (folder / "voice.onnx").write_bytes(b"\x08 something else")
        self.assertIn("was changed", self.make_list()[1])

    def test_list_refuses_unclear_licence(self):
        """Also if somebody has written the package by hand"""
        self.assertTrue(self.package()[0])
        folder = self.out / "en_GB-tiny_voice-low-1"
        card = folder / "MODEL_CARD"
        card.write_text("* License: See URL", encoding="utf-8")
        manifest = json.loads((folder / "manifest.json").read_text(encoding="utf-8"))
        for file in manifest["files"]:
            if file["name"] == "MODEL_CARD":
                file.update(voice_package.describe(card))
        (folder / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
        is_good, text = self.make_list()
        self.assertFalse(is_good)
        self.assertIn("licence", text)
        self.assertFalse((self.out / "voices.json").exists())

    @unittest.skipUnless(shutil.which("openssl"), "there is no openssl")
    def test_signature(self):
        self.assertTrue(self.package()[0])
        self.assertTrue(self.make_list()[0])
        key = self.folder / "key.pem"
        if subprocess.run(
            ["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(key)], capture_output=True
        ).returncode:
            self.skipTest("this openssl can't make such a key")
        is_good, text = self.run_tool("sign", "--key", key, self.out / "voices.json")
        if "rawin" in text:
            self.skipTest("this openssl is too old")
        self.assertTrue(is_good, text)
        self.assertEqual((self.out / "voices.json.sig").stat().st_size, 64)
        self.assertEqual((self.out / "voices.json.pub").stat().st_size, 32)
        self.assertFalse(self.run_tool("sign", "--key", self.voice, self.out / "voices.json")[0])


if __name__ == "__main__":
    unittest.main()
