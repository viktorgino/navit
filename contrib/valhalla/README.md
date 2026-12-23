# Prototype: routes with Valhalla

This is the program for decision gate G3 (which routing engine). It isn't part of Navit and isn't meant to be merged.
It links the library of [Valhalla](https://github.com/valhalla/valhalla) 3.9.3 and `navit_core` into one program,
calculates a route, converts it to a `RouteResult` and looks for each of its streets in a `.bin` map.

## Tiles

The official Python package has the programs that make tiles, also for Windows and ARM64. Unpack the wheel of
`pyvalhalla` from PyPI somewhere, then:

```sh
valhalla_build_admins -c valhalla.json region.osm.pbf   # knows where people drive on the left
valhalla_build_tiles -c valhalla.json -j 1 region.osm.pbf
valhalla_build_extract -c valhalla.json                 # one tar with an index
```

- On Windows use `-j 1`. With 6 threads, 5 of 9 builds crashed.
- `get_config()` of the Python package returns the same dictionary each time. Copy it if you need two configurations.

## Library, with MSYS2 UCRT64

It needs the headers of Boost, zlib and protobuf. **Use protobuf 3.21.12 (21.12), built from its release.** Newer ones
need Abseil, which is under the Apache License 2.0 and can't be linked with code that is GPL version 2 only.

```sh
cmake -S valhalla -B valhalla/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_TOOLS=OFF -DENABLE_DATA_TOOLS=OFF -DENABLE_SERVICES=OFF -DENABLE_HTTP=OFF -DENABLE_PYTHON_BINDINGS=OFF \
    -DENABLE_TESTS=OFF -DENABLE_GEOTIFF=OFF -DENABLE_LZ4=OFF -DBUILD_SHARED_LIBS=OFF \
    -DENABLE_THREAD_SAFE_TILE_REF_COUNT=ON -DProtobuf_DIR=<protobuf>/lib/cmake/protobuf \
    "-DCMAKE_CXX_FLAGS=-D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000007"
```

Two things don't work without help on MSYS2: the flags for the version of Windows (above), and `nmake`, which is only
used to make `third_party/tz/leapseconds`. Make this file with
`awk -v EXPIRES_LINE=0 -f leapseconds.awk leap-seconds.list > leapseconds` and replace `nmake` in
`src/baldr/CMakeLists.txt` with `true`.

`src/loki/tile_action.cc` (vector tiles, not needed here) includes `protozero/varint.hpp`, which is partly under the
Apache License 2.0. Leave this file out before anything is distributed.

## The program

```sh
cmake -B build -DNAVIT_BUILD_VALHALLA_PROBE=ON -DVALHALLA_SOURCE=<valhalla> -DVALHALLA_BUILD=<valhalla>/build \
    -DProtobuf_DIR=<protobuf>/lib/cmake/protobuf
cmake --build build --target valhalla_probe
valhalla_probe valhalla.json '{"costing":"auto","locations":[{"lat":51.48,"lon":-3.18},{"lat":53.31,"lon":-4.63}]}' wales.bin
```

With several requests all of them are calculated in one process, as in a program that keeps running, and the details are
about the last one. **Measure with this program and not with the Python package:** a new Python process needs about
70 ms more for its first route.
