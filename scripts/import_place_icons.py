#!/usr/bin/env python3
"""Copy the pictures for places from Pinhead, only the ones that Navit uses.

    git clone https://github.com/waysidemapping/pinhead.git
    git -C pinhead checkout 492a9fefac4d579f9e34a42b2d7a22e973ad4eee
    import_place_icons.py pinhead

Which ones these are is in navit/icons/places/places.json. The files stay as they are, only their line ends are the ones
of Linux and there is always one at the end. Pictures that begin with "navit_" aren't from Pinhead.

For another version change VERSION and CHECKSUM, and look at each picture that is different: Pinhead gives icons new names
sometimes, and not each of its pictures is suitable for everybody.
"""

import argparse
import hashlib
import json
import re
import sys
import xml.etree.ElementTree as ElementTree
from pathlib import Path

VERSION = "492a9fefac4d579f9e34a42b2d7a22e973ad4eee"
CHECKSUM = "4b94b15c3f49b9119a1f1c1b0b70c5aef08a22d77920878830adf0dfb9cbab09"
OWN = "navit_"
SVG = "{http://www.w3.org/2000/svg}"


def read(file):
    return file.read_bytes().replace(b"\r\n", b"\n").rstrip(b"\n") + b"\n"


def checksum(files):
    """Of the names and the contents, so that it is the same for a clone and for a downloaded archive"""
    ret = hashlib.sha256()
    for file in sorted(files, key=lambda file: file.name):
        ret.update(file.name.encode() + b"\0" + read(file) + b"\0")
    return ret.hexdigest()


def problem(picture):
    """What the file has besides a picture with a single colour. The program couldn't draw it, or it could be harmful."""
    try:
        root = ElementTree.fromstring(picture)
    except ElementTree.ParseError as error:
        return str(error)
    if root.tag != SVG + "svg" or root.attrib != {"viewBox": "0 0 15 15"}:
        return "it isn't a picture of 15 x 15"
    if not len(root) or any(path.tag != SVG + "path" or set(path.attrib) != {"d"} or len(path) for path in root):
        return "it has something else than paths"
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("pinhead", type=Path, help="folder with a copy of Pinhead")
    parser.add_argument("--any-version", action="store_true", help="don't check that it is the version of VERSION")
    arguments = parser.parse_args()

    target = Path(__file__).resolve().parent.parent / "navit" / "icons" / "places"
    table = json.loads((target / "places.json").read_text(encoding="utf-8"))
    # a text is the name of another entry
    entries = [*table["kinds"].values(), *table["tags"].values()]
    names = {entry["picture"] for entry in entries if isinstance(entry, dict)}

    icons = arguments.pinhead / "icons"
    found = checksum(icons.glob("*.svg"))
    if found != CHECKSUM and not arguments.any_version:
        sys.exit(f"{icons} isn't version {VERSION}, its checksum is {found}")

    errors = []
    for name in sorted(names):
        if not re.fullmatch("[a-z0-9_]+", name):
            errors.append(f"{name}: not a name of a picture")
        elif name.startswith(OWN):
            if not (target / f"{name}.svg").is_file():
                errors.append(f"{name}: there is no such picture of Navit")
        elif not (icons / f"{name}.svg").is_file():
            errors.append(f"{name}: Pinhead has no such icon")
        else:
            picture = read(icons / f"{name}.svg")
            error = problem(picture)
            if error:
                errors.append(f"{name}: {error}")
            else:
                (target / f"{name}.svg").write_bytes(picture)
    (target / "LICENSE.txt").write_bytes(read(arguments.pinhead / "LICENSE"))
    unused = sorted(file.name for file in target.glob("*.svg") if file.stem not in names)
    if unused:
        errors.append("not used any more, delete them: " + " ".join(unused))
    if errors:
        sys.exit("\n".join(errors))
    print(f"{len(names)} pictures")


if __name__ == "__main__":
    main()
