#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
#
# Copyright 2026 Navit Team
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
# documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
# rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
# persons to whom the Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
# Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
# WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
# COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
"""Makes packages of voices for Navit, and the list of them. The formats are described in docs/voice_package.rst.

    voice_package.py package --author "..." [...] en_GB-cori-high.onnx FOLDER
    voice_package.py list --number 1 --maker "..." FOLDER
    voice_package.py sign --key key.pem FOLDER/voices.json

The first one takes the three files of a voice of Piper: VOICE.onnx, VOICE.onnx.json and MODEL_CARD. The licence is the
one in MODEL_CARD and is never guessed: a voice is refused if it isn't clear there, or if not everybody may use the voice
for everything. It only copies files, and doesn't load the voice.

It needs nothing but Python. Only "sign" needs the program openssl.
"""

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import wave

MODEL, SETTINGS, LICENCE, CARD, SAMPLE = "voice.onnx", "voice.onnx.json", "LICENSE", "MODEL_CARD", "sample.wav"
MAX_SIZES = {MODEL: 500_000_000, SETTINGS: 1_000_000, LICENCE: 200_000, CARD: 200_000, SAMPLE: 6_000_000}
MAX_MANIFEST, MAX_LIST = 100_000, 1_000_000
ID = re.compile(r"[a-z]{2,3}(_([A-Z]{2}|[0-9]{3}))?(-[a-z0-9_]{1,40}){1,3}")
SPEAKER = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_-]{0,39}")
LANGUAGE = re.compile(r"[a-z]{2,3}(_([A-Z]{2}|[0-9]{3}))?")
RELEASE = re.compile(r"[0-9]{1,5}(\.[0-9]{1,5}){0,3}")
QUALITIES = ("x_low", "low", "medium", "high")
MAX_DEPTH = 8  # of the settings, of a manifest and of the list

# What a MODEL_CARD can say, in small letters and without the spaces. Everything else isn't clear enough.
CREATIVE_COMMONS = "https://creativecommons.org/"
PUBLIC_DOMAIN = "Public domain"
LICENCES = {
    PUBLIC_DOMAIN: ("", ["publicdomain"]),
    "CC0-1.0": (CREATIVE_COMMONS + "publicdomain/zero/1.0/", ["cc0", "cc01.0"]),
    "CC-BY-3.0": (CREATIVE_COMMONS + "licenses/by/3.0/", ["ccby3.0"]),
    "CC-BY-4.0": (CREATIVE_COMMONS + "licenses/by/4.0/", ["ccby4.0"]),
    "CC-BY-SA-3.0": (CREATIVE_COMMONS + "licenses/by-sa/3.0/", ["ccbysa3.0"]),
    "CC-BY-SA-4.0": (CREATIVE_COMMONS + "licenses/by-sa/4.0/", ["ccbysa4.0"]),
    "MIT": ("https://opensource.org/license/mit", ["mit", "mitlicense"]),
    "Apache-2.0": ("https://www.apache.org/licenses/LICENSE-2.0", ["apache2.0", "apachelicense2.0"]),
    "BSD-3-Clause": ("https://opensource.org/license/bsd-3-clause", ["bsd3clause"]),
}
# The text of these has to be in each copy, the others can be named with their address
WITH_TEXT = ("MIT", "Apache-2.0", "BSD-3-Clause")
# Wherever one of these is in the card, a "clear" licence isn't the whole truth
LIMITS = re.compile(r"all rights reserved|non-?\s?commercial|not licen[sc]ed|\bNC\b|no derivatives|personal use", re.I)


class Wrong(Exception):
    """Something that the user has to change"""


def lines(card, name):
    """:return: what the lines "* name: ..." of a MODEL_CARD say"""
    return [found.strip() for found in re.findall(rf"(?im)^[*-]\s*{name}\s*:[^\S\n]*(.*)$", card)]


def licence_of(card):
    """:return: the name in LICENCES. Raises Wrong if it isn't clear."""
    said = lines(card, "License")
    if not said or not all(said):
        raise Wrong("MODEL_CARD has no licence")
    limit = LIMITS.search(card)
    if limit:
        raise Wrong(f'the licence has limits, MODEL_CARD has "{limit.group()}"')

    def known(text):
        for name, (address, _) in LICENCES.items():
            if address and text.rstrip("/").removesuffix("/deed.en") == address.rstrip("/"):
                return name
        short = re.sub(r"[\s()_,-]|international|unported|version", "", text.lower())
        return next((name for name, (_, texts) in LICENCES.items() if short in texts), None)

    names = {known(text) for text in said}
    if None in names or len(names) != 1:
        raise Wrong(f'the licence isn\'t clear, MODEL_CARD says "{"; ".join(said)}"')
    return names.pop()


def check_card(card, model, quality):
    """Raises Wrong if a MODEL_CARD is about another voice: all of them have the same name"""

    def plain(text):
        return re.sub(r"[^a-z0-9_]+", "_", text.lower())

    language, name = (model.stem.split("-") + [""])[:2]
    spoken = next(iter(lines(card, "Language")), "").split(" ")[0]
    is_other = LANGUAGE.fullmatch(spoken) is not None and spoken != language
    title = re.search(r"(?im)^#+[ \t]*Model card for[ \t]+(.+?)[ \t]*(?:\(([a-z_]+)\))?[ \t\r]*$", card)
    if title:
        is_other = is_other or plain(title[1]) != plain(name) or (title[2] or quality).lower() != quality
    elif len(list(model.parent.glob("*.onnx"))) > 1:
        raise Wrong("MODEL_CARD doesn't say which of the voices in this folder it is about")
    if is_other:
        raise Wrong(f"MODEL_CARD is about another voice than {model.name}")


def one_line(name, text, longest):
    if not text.strip() or len(text) > longest or not text.isprintable():
        raise Wrong(f"the {name} has to be one line with at most {longest} letters")
    return text


def is_page(text):
    return re.fullmatch(r"https?://[^/\s@]+(/\S*)?", text) is not None and len(text) <= 500


def read(path, longest):
    try:
        if path.stat().st_size > longest:
            raise Wrong(f"{path} is too large")
        return path.read_bytes()
    except OSError as error:
        raise Wrong(f"can't read {path}: {error.strerror}") from error


def read_json(path, longest):
    """Reads only what Navit reads as well"""

    def refuse(number):
        raise ValueError(f"{number} isn't a number")

    def depth(value):
        inner = value.values() if isinstance(value, dict) else value if isinstance(value, list) else None
        return 0 if inner is None else 1 + max(map(depth, inner), default=0)

    try:
        ret = json.loads(read(path, longest).decode("utf-8"), parse_constant=refuse)
        is_good = isinstance(ret, dict) and depth(ret) <= MAX_DEPTH
    except (ValueError, RecursionError) as error:
        raise Wrong(f"{path} is damaged: {error}") from error
    if not is_good:
        raise Wrong(f"{path} is damaged")
    return ret


def check_settings(path, language, speaker):
    """Looks at the settings of a model like check_settings() in navit/core/voice_package.cpp. Navit would only refuse the
    voice after the whole download.

    :return: the settings"""
    settings = read_json(path, MAX_SIZES[SETTINGS])

    def fail(field):
        raise Wrong(f"{path.name} is wrong, Navit would refuse the voice: {field}")

    def part(name):
        if not isinstance(settings[name], dict):
            fail(name)
        return settings[name]

    def is_text(text, pattern):
        return isinstance(text, str) and re.fullmatch(pattern, text) is not None

    def is_number(number):
        return isinstance(number, (int, float)) and not isinstance(number, bool)

    rate = part("audio").get("sample_rate") if "audio" in settings else None
    if not is_number(rate) or not 8000 <= rate <= 48000 or rate != int(rate):
        fail("audio.sample_rate")
    if "language" in settings:
        said = part("language").get("code")
        if not is_text(said, LANGUAGE):
            fail("language.code")
        if said.split("_")[0] != language.split("_")[0]:
            raise Wrong(f"the voice is for {language}, but its settings are for {said}")
    if "espeak" in settings:
        voice = part("espeak").get("voice")
        if not is_text(voice, r"[A-Za-z0-9]+([_-][A-Za-z0-9]+)*") or len(voice) > 40:
            fail("espeak.voice")
    if "phoneme_type" in settings and not is_text(settings["phoneme_type"], r"[a-z_]{1,20}"):
        fail("phoneme_type")
    if "inference" in settings:
        for name, least in (("noise_scale", 0), ("length_scale", 0.2), ("noise_w", 0)):
            number = part("inference").get(name, 1)
            if not is_number(number) or not least <= number <= 5:
                fail(f"inference.{name}")
    if speaker:
        speakers = settings.get("speaker_id_map")
        if not SPEAKER.fullmatch(speaker) or not isinstance(speakers, dict) or speaker not in speakers:
            raise Wrong(f"the voice has no speaker {speaker}")
    return settings


def describe(path):
    """:return: size and hash of a file, for the manifest and the list"""
    digest = hashlib.sha256()
    with path.open("rb") as file:
        while block := file.read(1 << 20):
            digest.update(block)
    return {"size": path.stat().st_size, "sha256": digest.hexdigest()}


def check_sample(path):
    try:
        with wave.open(str(path), "rb") as sound:
            is_good = sound.getsampwidth() == 2 and sound.getnchannels() in (1, 2)
            is_good = is_good and 8000 <= sound.getframerate() <= 48000
            is_good = is_good and 0 < sound.getnframes() <= 30 * sound.getframerate()
    except (OSError, EOFError, wave.Error) as error:
        raise Wrong(f"can't read the sample {path}: {error}") from error
    if not is_good or path.stat().st_size > MAX_SIZES[SAMPLE]:
        raise Wrong("the sample needs 16 bits, one or two channels, 8000 to 48000 Hz and at most 30 seconds")


def make_package(arguments):
    """Copies the files of a voice into a new folder and describes them there"""
    model = arguments.voice
    settings_file = model.with_name(model.name + ".json")
    language, name, quality = (model.stem.split("-") + ["", ""])[:3]
    settings = check_settings(settings_file, language, arguments.speaker)
    said = settings.get("language", {}).get("code", language)
    if said != language:
        raise Wrong(f"{model.name} is for {language}, but its settings are for {said}")
    card = read(model.with_name(CARD), MAX_SIZES[CARD]).decode("utf-8", "replace")
    check_card(card, model, quality)
    licence = licence_of(card)
    address = LICENCES[licence][0]

    if not model.is_file() or not 0 < model.stat().st_size <= MAX_SIZES[MODEL]:
        raise Wrong(f"{model} isn't there, or has a strange size")
    with model.open("rb") as file:
        if file.read(1) != b"\x08":
            raise Wrong(f"{model} isn't an ONNX model")
    voice = "-".join(filter(None, [language, name, quality, (arguments.speaker or "").lower()]))
    voice = arguments.id or voice
    if len(voice) > 60 or not ID.fullmatch(voice) or not voice.startswith(language + "-"):
        raise Wrong(f"{voice} can't be the id of a voice, choose another one with --id")
    if arguments.min_navit and not RELEASE.fullmatch(arguments.min_navit):
        raise Wrong(f"{arguments.min_navit} isn't a version like 0.6.0")
    source = arguments.source or next(iter(lines(card, "URL")), "")
    if not is_page(source):
        raise Wrong("MODEL_CARD has no address of a page about the voice, add it with --source")
    text = read(arguments.licence_text, MAX_SIZES[LICENCE]).decode("utf-8", "replace") if arguments.licence_text else ""
    if licence in WITH_TEXT and not text:
        raise Wrong(f"the text of the licence {licence} has to be in the package, add it with --licence-text")
    author = one_line("author", arguments.author, 200)
    title = one_line("name", arguments.name or name.replace("_", " ").title(), 60)
    if arguments.sample:
        check_sample(arguments.sample)

    manifest = {
        "format": "navit-voice",
        "version": "1.0",
        "voice": voice,
        "build": arguments.build,
        "name": title,
        "language": language,
        "author": author,
        "source": source,
        "licence": {"name": licence, **({"url": address} if address else {})},
    }
    if quality in QUALITIES:
        manifest["quality"] = quality
    if arguments.speaker:
        manifest["speaker"] = arguments.speaker
    if arguments.min_navit:
        manifest["min_navit"] = arguments.min_navit

    folder = arguments.folder / f"{voice}-{arguments.build}"
    folder.mkdir(parents=True)  # never over another one, a build is published only once
    try:
        shutil.copyfile(model, folder / MODEL)
        shutil.copyfile(settings_file, folder / SETTINGS)
        shutil.copyfile(model.with_name(CARD), folder / CARD)
        notice = f"{title}, a voice for text to speech\nMade by: {author}\nSource: {source}\nLicence: {licence}\n"
        notice += f"{address}\n" if address else ""
        notice += "The files of the voice weren't changed. MODEL_CARD has more about it.\n"
        (folder / LICENCE).write_text(notice + (f"\n{text}" if text else ""), encoding="utf-8", newline="\n")
        if arguments.sample:
            shutil.copyfile(arguments.sample, folder / SAMPLE)
        manifest["files"] = [
            {"name": file, **describe(folder / file)} for file in MAX_SIZES if (folder / file).exists()
        ]
        if any(file["size"] > MAX_SIZES[file["name"]] for file in manifest["files"]):
            raise Wrong("the text of the licence is too long")
        write_json(folder / "manifest.json", manifest)
    except BaseException:
        shutil.rmtree(folder)
        raise
    print(f"{folder}: {title}, {licence}, {sum(file['size'] for file in manifest['files']) / 1e6:.1f} MB")


def write_json(path, content):
    path.write_text(json.dumps(content, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")


def check_package(folder):
    """:return: the manifest of a package whose files are all as it says"""
    manifest = read_json(folder / "manifest.json", MAX_MANIFEST)
    try:
        if manifest["format"] != "navit-voice" or not ID.fullmatch(manifest["voice"]):
            raise Wrong(f"{folder} has no voice for Navit")
        names = [file["name"] for file in manifest["files"]]
        if not set(names) <= set(MAX_SIZES) or not {MODEL, SETTINGS, LICENCE, CARD} <= set(names):
            raise Wrong(f"{folder} has other files than a voice")
        for file in manifest["files"]:
            if {"name": file["name"], **describe(folder / file["name"])} != file:
                raise Wrong(f"{folder / file['name']} was changed")
        check_settings(folder / SETTINGS, manifest["language"], manifest.get("speaker"))
        licence = licence_of((folder / CARD).read_text(encoding="utf-8", errors="replace"))
        if manifest["licence"]["name"] != licence:
            raise Wrong(f"{folder} has another licence than its MODEL_CARD")
        if not manifest["author"] or not is_page(manifest["source"]):
            raise Wrong(f"{folder} doesn't tell who has made it")
    except (KeyError, TypeError, AttributeError, OSError) as error:
        raise Wrong(f"{folder} is damaged: {error!r}") from error
    return manifest


def make_list(arguments):
    """Describes the last build of each package below a folder, in a file there"""
    path = arguments.folder / arguments.file
    number = arguments.number
    if path.exists():
        last = read_json(path, MAX_LIST).get("number", 0)
        number = number or last + 1
        if number <= last:
            raise Wrong(f"the last list has the number {last}, Navit refuses one that isn't higher")
    voices = {}
    for manifest_file in sorted(arguments.folder.glob("*/manifest.json")):
        folder = manifest_file.parent
        manifest = check_package(folder)
        if manifest["build"] <= voices.get(manifest["voice"], {"build": 0})["build"]:
            continue
        entry = {key: value for key, value in manifest.items() if key not in ("format", "version", "files", "speaker")}
        entry["download"] = sum(file["size"] for file in manifest["files"])
        entry["manifest"] = {"url": f"{folder.name}/manifest.json", **describe(manifest_file)}
        if (folder / SAMPLE).exists():
            entry["sample"] = {"url": f"{folder.name}/{SAMPLE}", **describe(folder / SAMPLE)}
        voices[manifest["voice"]] = entry
    if not voices:
        raise Wrong(f"there are no packages in {arguments.folder}")
    created = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    write_json(
        path,
        {
            "format": "navit-voices",
            "version": "1.0",
            "number": number or 1,
            "created": created,
            "maker": one_line("maker", arguments.maker, 100),
            "voices": list(voices.values()),
        },
    )
    print(f"{path}: {len(voices)} voices, number {number or 1}. It has to be signed now.")


def openssl(*command):
    try:
        return subprocess.run(["openssl", *command], check=True, capture_output=True).stdout
    except (OSError, subprocess.CalledProcessError) as error:
        raise Wrong(
            f"openssl can't do it: {getattr(error, 'stderr', b'').decode(errors='replace') or error}"
        ) from error


def sign(arguments):
    """Writes the signature of a list and the public key beside it"""
    path = arguments.list
    read_json(path, MAX_LIST)
    signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", str(arguments.key), "-in", str(path))
    # 12 bytes say what it is, the rest is the key itself (RFC 8410)
    public = openssl("pkey", "-in", str(arguments.key), "-pubout", "-outform", "DER")[12:]
    if len(signature) != 64 or len(public) != 32:
        raise Wrong(f"{arguments.key} isn't a key for Ed25519")
    path.with_name(path.name + ".sig").write_bytes(signature)
    path.with_name(path.name + ".pub").write_bytes(public)
    print(f"{path} is signed with the key {public.hex()}")


def build_number(text):
    number = int(text)
    if not 1 <= number <= 999_999_999:
        raise ValueError
    return number


def main(arguments=None):
    parser = argparse.ArgumentParser(description="Makes packages of voices for Navit, and the list of them")
    commands = parser.add_subparsers(required=True, metavar="COMMAND")

    package = commands.add_parser("package", help="make a package of a voice of Piper")
    package.add_argument("voice", type=pathlib.Path, help="VOICE.onnx, with VOICE.onnx.json and MODEL_CARD beside it")
    package.add_argument("folder", type=pathlib.Path, help="where the folder of the package is made")
    package.add_argument("--build", type=build_number, default=1, help="higher than the one before, 1 if it is missing")
    package.add_argument("--author", required=True, help="who has made the voice. MODEL_CARD often doesn't say it.")
    package.add_argument("--source", help="address of a page about it, instead of the one in MODEL_CARD")
    package.add_argument("--licence-text", type=pathlib.Path, help="a file with the text of the licence")
    package.add_argument("--sample", type=pathlib.Path, help="a WAV file with the voice, the sentence is in the docs")
    package.add_argument("--speaker", help="one of several ones in the voice")
    package.add_argument("--name", help="for the driver, instead of the one in the name of the file")
    package.add_argument("--id", help="like en_GB-cori-high, instead of the name of the file")
    package.add_argument("--min-navit", help="the oldest version of Navit that can use it, like 0.6.0")
    package.set_defaults(run=make_package)

    entries = commands.add_parser("list", help="make the list of all packages in a folder")
    entries.add_argument("folder", type=pathlib.Path, help="the one with the folders of the packages")
    entries.add_argument("--maker", required=True, help="who offers the voices, the driver sees it")
    entries.add_argument("--number", type=build_number, help="one more than in the last list if it is missing")
    entries.add_argument("--file", default="voices.json", help="its name, voices.json if it is missing")
    entries.set_defaults(run=make_list)

    signer = commands.add_parser("sign", help="sign a list")
    signer.add_argument("list", type=pathlib.Path)
    signer.add_argument(
        "--key", type=pathlib.Path, required=True, help='from "openssl genpkey -algorithm ed25519 -out key.pem"'
    )
    signer.set_defaults(run=sign)

    options = parser.parse_args(arguments)
    try:
        options.run(options)
    except (Wrong, OSError) as error:
        print(f"voice_package.py: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
