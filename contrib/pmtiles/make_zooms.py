#!/usr/bin/env python3
"""Writes zooms.txt: at which zoom levels the map needs the items of each type.

A tile of the map with the zoom z is used to draw the order z of the layouts, so the layouts decide it: an item is kept
from the lowest order on that a layout for cars shows it with. What only the other layouts show is kept from
OTHER_ZOOM on. Run it again when the layouts change: python make_zooms.py
"""

import json
import re
from pathlib import Path

# the other layouts can miss something below OTHER_ZOOM, see README.md
CAR_LAYOUTS = {"Car", "Car-dark", "Car-Modern", "Car-Android"}
OTHER_ZOOM = 12
MAX_ZOOM = 14

here = Path(__file__).resolve().parent
navit = here.parents[1] / "navit"


def item_types():
    """The number of each type. The ones of lines and areas begin at 0x80000000 and 0xc0000000."""
    types, number = {}, 0
    for line in (navit / "item_def.h").read_text(encoding="utf-8").splitlines():
        if match := re.match(r"\s*ITEM2\((\w+)\s*,\s*(\w+)\)", line):
            number = int(match[1], 0)
            types[match[2]] = number
        elif match := re.match(r"\s*ITEM\((\w+)\)", line):
            types[match[1]] = number
        else:
            continue
        number += 1
    return types


def item_graphs():
    """What the layouts draw: the name of the layout, the types, the lowest order and the kinds of the elements"""
    for file in sorted((navit / "config").glob("navit_layout_*.json")):
        layout = json.loads(file.read_text(encoding="utf-8"))
        for layer in layout["layers"]:
            if layer.get("enabled") == "no":
                continue
            for graph in layer.get("itemgraphs", []):
                order = re.match(r"\d*", str(graph.get("order", "")).strip())[0]
                elements = {element["type"] for element in graph.get("elements", [])}
                for name in graph["item_types"].split(","):
                    yield layout["name"], name.strip(), int(order or 0), elements


types = item_types()
shown, texts = {}, {}
for layout, name, order, elements in item_graphs():
    if name not in types or not elements:
        continue
    if layout not in CAR_LAYOUTS:
        order = max(order, OTHER_ZOOM)
    order = min(order, MAX_ZOOM)
    shown[name] = min(shown.get(name, MAX_ZOOM), order)
    if elements & {"text", "circle"}:
        texts[name] = min(texts.get(name, MAX_ZOOM), order)

with open(here / "zooms.txt", "w", encoding="utf-8", newline="\n") as output:
    output.write("# Made by make_zooms.py: type, kind, first zoom with the items, first zoom with their names\n")
    for name in sorted(shown, key=types.get):
        kind = "area" if types[name] >= 0xC0000000 else "line" if types[name] >= 0x80000000 else "point"
        output.write(f"{name} {kind} {shown[name]} {texts.get(name, '-')}\n")
