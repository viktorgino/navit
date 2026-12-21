#!/usr/bin/env python3
"""Convert a layout of older versions of Navit (XML) to the JSON files that are used now.

    convert_layout.py navit_layout_car.xml [navit_layout_car.json]

A complete navit.xml can be used, too. If it has several layouts the name of each one is added to the name of the file.
Layers that are only references to another layout (with XInclude) are copied from there, if it is in the same folder.
"""

import argparse
import copy
import json
import re
import sys
import xml.etree.ElementTree as ElementTree
from pathlib import Path

XINCLUDE = "{http://www.w3.org/2001/XInclude}include"
NUMBERS = {
    "active",
    "directed",
    "distance",
    "h",
    "icon_h",
    "icon_w",
    "interval",
    "offset",
    "oneway",
    "radius",
    "rotation",
    "text_size",
    "underground_alpha",
    "w",
    "width",
    "x",
    "y",
}
ELEMENTS = {"arrows", "circle", "icon", "image", "polygon", "polyline", "spikes", "text"}
ATTRIBUTES = {
    "layout": {"active", "color", "daylayout", "font", "icon_h", "icon_w", "name", "nightlayout", "underground_alpha"},
    "cursor": {"h", "interval", "name", "sequence_range", "w"},
    "layer": {"active", "details", "enabled", "name", "order", "ref"},
    "itemgra": {"angle_range", "item_types", "order", "sequence_range", "speed_range"},
    "arrows": {"color", "oneway", "width"},
    "circle": {"background_color", "color", "radius", "text_size", "width"},
    "icon": {"h", "rotation", "src", "w", "x", "y"},
    "image": set(),
    "polygon": {"color", "h", "rotation", "src", "w", "x", "y"},
    "polyline": {"color", "dash", "directed", "offset", "radius", "width"},
    "spikes": {"color", "distance", "width"},
    "text": {"background_color", "color", "text_size"},
}


def warn(text):
    print(f"warning: {text}", file=sys.stderr)


def attributes(element):
    ret = {}
    for name, value in element.attrib.items():
        if name not in ATTRIBUTES[element.tag]:
            warn(f"{element.tag} doesn't support {name}={value!r}")
        elif name in NUMBERS:
            ret[name] = {"yes": 1, "no": 0}[value] if value in ("yes", "no") else int(value, 0)
        else:
            ret[name] = value
    return ret


def convert_itemgra(itemgra):
    ret = attributes(itemgra)
    ret["elements"] = []
    for child in itemgra:
        if child.tag not in ELEMENTS:
            warn(f"itemgra doesn't support {child.tag}")
            continue
        element = {"type": child.tag, **attributes(child)}
        coords = [{"x": int(c.get("x")), "y": int(c.get("y"))} for c in child.findall("coord")]
        if coords:
            element["coords"] = coords
        ret["elements"].append(element)
    return ret


def convert_layout(layout):
    ret = attributes(layout)
    ret["cursors"] = []
    ret["layers"] = []
    for child in layout:
        if child.tag == "cursor":
            ret["cursors"].append(
                {**attributes(child), "itemgra": [convert_itemgra(i) for i in child.findall("itemgra")]}
            )
        elif child.tag == "layer":
            layer = attributes(child)
            itemgraphs = [convert_itemgra(i) for i in child.findall("itemgra")]
            if itemgraphs or "ref" not in layer:
                layer["itemgraphs"] = itemgraphs
            ret["layers"].append(layer)
        else:
            warn(f"layout doesn't support {child.tag}")
    return ret


def resolve_includes(parent, folder):
    """Replace <xi:include xpointer="xpointer(/config/navit/layout[@name='Car']/layer[@name='polygons'])"/>"""
    for index, child in enumerate(list(parent)):
        if child.tag != XINCLUDE:
            resolve_includes(child, folder)
            continue
        names = re.findall(r"/(\w+)\[@name='([^']*)'\]", child.get("xpointer", ""))
        found = [e for e in find_all_layouts(folder) if names and e.get("name") == names[0][1]]
        for tag, name in names[1:]:
            found = [e for f in found for e in f.findall(tag) if e.get("name") == name]
        if not found:
            warn(f"can't find {child.attrib}")
            parent.remove(child)
        else:
            parent[index] = copy.deepcopy(found[0])


def find_all_layouts(folder):
    for file in sorted(folder.glob("*.xml")):
        yield from read_layouts(file)


def read_layouts(file):
    text = file.read_text(encoding="utf-8")
    text = re.sub(r"<\?xml.*?\?>|<!DOCTYPE[^>]*>", "", text)
    root = ElementTree.fromstring(f"<root>{text}</root>")
    return list(root.iter("layout"))


def to_text(value, indent=0, width=110):
    """Like json.dumps(), but what fits into a line isn't split"""
    line = json.dumps(value, ensure_ascii=False)
    if not isinstance(value, (dict, list)) or not value or len(line) + indent <= width:
        return line
    space = " " * (indent + 4)
    if isinstance(value, dict):
        parts = [f"{space}{json.dumps(k)}: {to_text(v, indent + 4, width)}" for k, v in value.items()]
        return "{\n" + ",\n".join(parts) + "\n" + " " * indent + "}"
    parts = [space + to_text(v, indent + 4, width) for v in value]
    return "[\n" + ",\n".join(parts) + "\n" + " " * indent + "]"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    args = parser.parse_args()

    layouts = read_layouts(args.input)
    if not layouts:
        sys.exit(f"{args.input} has no layout")
    output = args.output or args.input.with_suffix(".json")
    for layout in layouts:
        resolve_includes(layout, args.input.parent)
        file = output
        if len(layouts) > 1:
            file = output.with_name(f"navit_layout_{re.sub('[^a-z0-9]+', '_', layout.get('name').lower())}.json")
        file.write_text(to_text(convert_layout(layout)) + "\n", encoding="utf-8", newline="\n")
        print(file)


if __name__ == "__main__":
    main()
