#!/usr/bin/env python3
"""Make the .tar files, which are the routing data of the invented places in the .osm files with the same names.

It needs the programs of Valhalla, which can be installed in a virtual environment. That has to be active, so that
they are in PATH:

    pip install pyvalhalla==3.9.3
    python make_town.py [choices ...]

Without a name it makes all of them. "detour" and "faster" have no .osm file, see detour() and faster().

The files only have to be made again after a change of the places, or if a new version of Valhalla can't read them
anymore. The driver takes any file with an index, so this also shows how the files of the packages are made.
"""

import io
import json
import math
import pathlib
import struct
import subprocess
import sys
import tarfile
import tempfile
import xml.etree.ElementTree as ElementTree
import zlib

import valhalla

HERE = pathlib.Path(__file__).resolve().parent
DATASET = 20261101  # in all tiles, the tests expect it


# Valhalla only reads .osm.pbf. This writes the few parts of the format that are needed for the town, see
# https://wiki.openstreetmap.org/wiki/PBF_Format


def varint(value):
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    out.append(value)
    return bytes(out)


def field(number, value):
    if isinstance(value, int):
        return varint(number << 3) + varint(value)
    if isinstance(value, str):
        value = value.encode()
    return varint(number << 3 | 2) + varint(len(value)) + value


def packed(number, values):
    return field(number, b"".join(varint(value) for value in values))


def signed(value):
    return value * 2 if value >= 0 else -value * 2 - 1


def differences(values):
    return [signed(b - a) for a, b in zip([0] + values, values)]


def blob(kind, data):
    content = field(2, len(data)) + field(3, zlib.compress(data, 9))
    header = field(1, kind) + field(3, len(content))
    return struct.pack(">I", len(header)) + header + content


def to_pbf(osm):
    texts = [""]

    def text(value):
        if value not in texts:
            texts.append(value)
        return texts.index(value)

    nodes = osm.findall("node")
    dense = packed(1, differences([int(node.get("id")) for node in nodes]))
    dense += packed(8, differences([round(float(node.get("lat")) * 1e7) for node in nodes]))
    dense += packed(9, differences([round(float(node.get("lon")) * 1e7) for node in nodes]))
    ways = b""
    for way in osm.findall("way"):
        tags = [(text(tag.get("k")), text(tag.get("v"))) for tag in way.findall("tag")]
        ways += field(
            3,
            field(1, int(way.get("id")))
            + packed(2, [key for key, _ in tags])
            + packed(3, [value for _, value in tags])
            + packed(8, differences([int(nd.get("ref")) for nd in way.findall("nd")])),
        )
    relations = b""
    for relation in osm.findall("relation"):
        tags = [(text(tag.get("k")), text(tag.get("v"))) for tag in relation.findall("tag")]
        members = relation.findall("member")
        relations += field(
            4,
            field(1, int(relation.get("id")))
            + packed(2, [key for key, _ in tags])
            + packed(3, [value for _, value in tags])
            + packed(8, [text(member.get("role")) for member in members])
            + packed(9, differences([int(member.get("ref")) for member in members]))
            + packed(10, [["node", "way", "relation"].index(member.get("type")) for member in members]),
        )
    header = field(4, "OsmSchema-V0.6") + field(4, "DenseNodes")
    data = field(1, b"".join(field(1, value) for value in texts))
    data += field(2, field(2, dense)) + field(2, ways)
    if relations:
        data += field(2, relations)
    return blob("OSMHeader", header) + blob("OSMData", data)


def new_place():
    """An empty map, and two functions that add to it: node(lat, lon) and way(name, highway, nodes, other tags)"""
    osm = ElementTree.Element("osm")
    ways = []

    def node(lat, lon):
        number = len(osm) + 1
        ElementTree.SubElement(osm, "node", id=str(number), lat=f"{lat:.7f}", lon=f"{lon:.7f}")
        return number

    def way(name, highway, nodes, **tags):
        ways.append(ElementTree.Element("way", id=str(len(ways) + 1)))
        for number in nodes:
            ElementTree.SubElement(ways[-1], "nd", ref=str(number))
        for key, value in {"highway": highway, "name": name, **tags}.items():
            ElementTree.SubElement(ways[-1], "tag", k=key, v=value)

    return osm, ways, node, way


def detour():
    """Two places 30 km apart. The main road between them makes a detour of 60 km, and a lane in the middle saves it.

    Main Street 1 begins at 46.00 N 29.90 W and Main Street 2 ends at 46.27 N. Lane is between 46.12 N and 46.15 N, and
    Long Road is the main road in the east of it. Valhalla only ignores small roads that are far away from both places
    after it has come from 100 of them back to a main road, so there are many short streets beside it at the ends.
    """
    osm, ways, node, way = new_place()
    middle = []
    for number, (begin, step) in enumerate(((46.0, 0.001), (46.27, -0.001)), 1):
        main = [node(begin + i * step, -29.9) for i in range(121)]
        way(f"Main Street {number}", "primary", main)
        for i in range(1, 116):
            way("Side Street", "residential", [main[i - 1], node(begin + (i - 0.5) * step, -29.8995), main[i]])
        middle.append(main[-1])
    way("Lane", "unclassified", middle)
    way("Long Road", "primary", [middle[0], node(46.12, -29.5), node(46.15, -29.5), middle[1]])
    osm.extend(ways)
    return osm


# The rows of faster(): the length of the short road and how much longer the other one is, both in meters, the speeds of
# Main Road and of the lanes, and how many lanes there are.
FASTER = [
    (6000, 550, 60, 60, 24, {}),  # 47.0 N: the lanes save less than 45 seconds
    (6000, 800, 60, 60, 24, {}),  # 47.1 N: more than that
    (36000, 1300, 60, 60, 24, {}),  # 47.2 N: more than a minute, but less than 5 % of the time
    (36000, 2400, 60, 60, 24, {}),  # 47.3 N: more than that
    (6000, -600, 40, 60, 40, {}),  # 47.4 N: two minutes, but the lanes are the longer way
    (6000, 800, 60, 60, 24, {"motor_vehicle": "destination"}),  # 47.5 N: the lanes are only for destinations
]


def faster():
    """Six rows that aren't connected, in each one a main road and many lanes lead from the west to the east:

           ___Main Road___
          /               \
      W ==---Lane 1, 2...---== E, then Yard, which is only for destinations

    West Road begins at 30.02 W, W is at 30 W. The lanes have so many names that Valhalla prefers the main road. E is
    where the row ends, East Road is 0.02 degrees long too, and Yard goes 200 m to the south from its middle.
    """
    osm, ways, node, way = new_place()
    for row, (length, longer, speed, lane_speed, lanes, tags) in enumerate(FASTER):
        lat = 47 + row / 10
        meters = 111195 * math.cos(math.radians(lat))  # one degree to the east

        def road(length, number):
            """Points of a road from W to E, with a bend to the north or south in the middle if it is the longer one"""
            north = math.sqrt(max((length / 2) ** 2 - (direct / 2) ** 2, 0)) / 111195
            return [
                node(lat + north * (1 - abs(2 * i / number - 1)), -30 + direct / meters * i / number)
                for i in range(1, number)
            ]

        direct = min(length, length + longer)
        east = -30 + direct / meters
        begin, end, yard = node(lat, -30), node(lat, east), node(lat, east + 0.01)
        way("West Road", "primary", [node(lat, -30.02), begin], maxspeed="60")
        way("East Road", "primary", [end, yard, node(lat, east + 0.02)], maxspeed="60")
        way("Yard", "residential", [yard, node(lat - 0.0018, east + 0.01)], motor_vehicle="destination")
        way("Main Road", "primary", [begin, *road(length + longer, 20), end], maxspeed=str(speed))
        points = [begin, *road(length, lanes), end]
        for i in range(lanes):
            way(f"Lane {i + 1}", "tertiary", points[i : i + 2], maxspeed=str(lane_speed), **tags)
    osm.extend(ways)
    return osm


def build_tiles(name, folder):
    made = {"detour": detour, "faster": faster}
    places = made[name]() if name in made else ElementTree.parse(HERE / f"{name}.osm")
    (folder / "places.osm.pbf").write_bytes(to_pbf(places))
    (folder / "tiles").mkdir()
    (folder / "tiles.tar").touch()  # only for the check of the configuration, which has more than is needed
    config = valhalla.get_config(tile_dir=str(folder / "tiles"), tile_extract=str(folder / "tiles.tar"))
    mjolnir = config["mjolnir"]
    for key in ("tile_extract", "traffic_extract", "admin", "timezone", "landmarks", "transit_dir"):
        mjolnir.pop(key, None)
    # One thread, so that the file is always the same. No streets for bicycles and pedestrians, like the data for cars
    mjolnir.update(dataset_id=DATASET, concurrency=1, include_bicycle=False, include_pedestrian=False)
    mjolnir["data_processing"]["use_admin_db"] = False
    config["additional_data"].pop("elevation", None)
    (folder / "config.json").write_text(json.dumps(config))
    subprocess.run(
        [sys.executable, "-m", "valhalla", "valhalla_build_tiles"]
        + ["-c", str(folder / "config.json"), "-j", "1", str(folder / "places.osm.pbf")],
        check=True,
    )


def make_tar(tiles, out):
    """The first file is index.bin: the position, the id and the size of each tile"""
    files = sorted(tiles.rglob("*.gph"))
    position = 512 + (16 * len(files) + 511) // 512 * 512
    index = b""
    for file in files:
        level, *number = file.relative_to(tiles).with_suffix("").parts
        size = file.stat().st_size
        index += struct.pack("<QII", position + 512, int(level) | int("".join(number)) << 3, size)
        position += 512 + (size + 511) // 512 * 512
    with tarfile.open(out, "w", format=tarfile.USTAR_FORMAT) as tar:

        def add(name, data):  # without the time and the owner
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))

        add("index.bin", index)
        for file in files:
            add(file.relative_to(tiles).as_posix(), file.read_bytes())
    print(out, len(files), "tiles", out.stat().st_size, "bytes")


for name in sys.argv[1:] or ("town", "streets", "junctions", "choices", "hours", "detour", "faster"):
    with tempfile.TemporaryDirectory() as temporary:
        build_tiles(name, pathlib.Path(temporary))
        make_tar(pathlib.Path(temporary) / "tiles", HERE / f"{name}.tar")
