==============
Building Navit
==============

Navit is written in C++20 and uses Qt 6. The same steps work on Linux, Windows and embedded Linux.

Dependencies
============

Required:

* CMake 3.21 or newer, and Ninja or another build tool
* A compiler with C++20: GCC, Clang or MSVC 2022. It also has to compile C for SQLite and Monocypher, see
  ``NAVIT_ENABLE_PACKAGE_SEARCH`` and ``NAVIT_ENABLE_DOWNLOADS``.
* Qt 6 with the modules Core, Gui, Network, Quick and Svg. The automated builds use Qt 6.9.1.
* zlib

Optional, CMake uses them if they are installed:

* Qt Shader Tools and the private headers of Qt Gui, with Qt 6.7 or newer: the map with a 3D view, see ``"renderer"`` in
  the configuration. Only the program ``qsb`` of Qt Shader Tools is used, and only during the build. Without them and
  without Qt Quick 3D, Navit draws the map in 2D.
* Qt Quick 3D: another way to draw the same 3D view, only to compare them. See ``NAVIT_ENABLE_QUICK3D``.
* Qt Positioning: the position from the operating system
* Qt TextToSpeech: spoken directions
* Qt Multimedia: the sound of the speed warning, and voices that are programs of their own (see :doc:`speech_engine`)
* Qt Linguist Tools: the translations
* Qt Test: the automated tests
* liblzma
* libzstd: maps can be installed and updated in the program, see ``NAVIT_ENABLE_DOWNLOADS``

Only for ``NAVIT_ENABLE_VALHALLA``: the headers of Boost, version 1.71 or newer. Valhalla and protobuf are downloaded and
built.

.. note::

   Navit doesn't need GLib, protobuf-c, fontconfig or Freetype.

   maptool, which makes maps from OpenStreetMap data, is not part of this source tree any more. Use the maptool of
   `upstream Navit <https://github.com/navit-gps/navit>`_, the format of the maps is the same.

On Debian 13 (trixie), the script of the job ``embedded-linux`` in ``.github/workflows/ci.yml`` lists the packages.
Packages of Navit have to depend on ``qt6-svg-plugins`` and on the ``qml6-module-…`` packages of that list, otherwise
the icons are missing or the window doesn't open.

On Windows, MSYS2 has all of them for its UCRT64 environment.

Building and testing
====================

.. code-block:: bash

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure

The tests don't need a screen, a GPS receiver or a network connection. ``cmake --build build --target all_qmllint``
checks the QML files.

``test_screens`` shows all screens of the user interface in several sizes, by day and night. It saves them as pictures if
``NAVIT_TEST_SCREENSHOTS`` is set to a folder. Compare them before and after a change of the interface:

.. code-block:: sh

    NAVIT_TEST_SCREENSHOTS=before build/test_screens

Checking the threads
====================

The core, the user interface, the drawing and the map tiles have their own threads. ThreadSanitizer finds data that two
of them use at the same time, but only with a Qt that is built with it, too. With the Qt of a distribution it reports
hundreds of things that are right.

On Debian, get the sources of the Qt version that is installed, with ``apt-get source`` and ``apt-get build-dep``. Build
qtbase, qtshadertools, qtsvg and qtdeclarative one after the other, and install all of them into the same folder:

* qtbase with ``-DFEATURE_sanitize_thread=ON -DFEATURE_reduce_relocations=OFF`` and the same features as the package of
  the distribution (ICU, GLib, fontconfig, XCB and so on), because the other plugins and modules still come from there
* the other ones with ``-DFEATURE_sanitize_thread=ON -DECM_ENABLE_SANITIZERS=thread`` and with ``CMAKE_PREFIX_PATH`` set
  to that folder
* all of them with ``-DQT_HOST_PATH=/usr``, so that the tools of the distribution are used, and with
  ``-DCMAKE_BUILD_TYPE=RelWithDebInfo``, so that the reports have line numbers

This takes some hours on a small computer, but only once. Navit itself is built with the Qt of the distribution, the
script takes the other one when the tests run:

.. code-block:: bash

    cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_CXX_FLAGS="-fsanitize=thread -fno-omit-frame-pointer" \
        -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread -DCMAKE_SHARED_LINKER_FLAGS=-fsanitize=thread \
        -DCMAKE_MODULE_LINKER_FLAGS=-fsanitize=thread
    cmake --build build-tsan
    scripts/thread_check.sh build-tsan /opt/qt-tsan
    scripts/thread_check.sh build-tsan /opt/qt-tsan test_gui

Everything is about ten times slower, so tests must not depend on how long something takes. A test fails if anything is
reported. ``tests/tsan.supp`` lists what is known to be harmless in Qt, with the reasons.

Measuring
=========

The program ``navit_benchmark``, which is built together with the tests, measures how long some parts of Navit take and
how much memory they allocate. Use a build of the type ``Release`` or ``RelWithDebInfo``:

.. code-block:: bash

    build/navit_benchmark --output before.json
    build/navit_benchmark --filter gps_fix/router

It writes JSON, so that the results of two versions or of two computers can be compared. ``--list`` shows what can be
measured. The test ``benchmark`` only checks that the program works.

The program ``navit_tile_times`` measures how long it takes to build the tiles of the renderer from a map, and on Windows
also the memory that this needs. It compares maps of the same region in different formats: a binfile, vector tiles with
the ending ``.pmtiles``, or the folder of a map package. Several maps are drawn together. With ``--to`` it builds what a
driver sees on the way, otherwise the tiles around the place from near to far:

.. code-block:: bash

    build/navit_tile_times --map wales.pmtiles --center 51.5135,-3.2280 --to 51.4700,-3.1500 --threads 4

The program ``navit_matching_quality`` tells how often the vehicle is on the right street. It drives through invented
streets where that is hard to know: beside a service road, at the exit of a motorway, below a bridge, on a car park, and
more. It does that with many receivers that are wrong in different ways, for example between high houses, with reflections
that last for several seconds, or without a direction, and always with the same random numbers. It also drives on random ways through a real map if there is one. Run it after each change of
``MapMatcher``, ``Tracking`` or ``RouteFollower``, and with ``--single-positions`` to compare it with the way without a
history:

.. code-block:: bash

    build/navit_matching_quality --seeds 30
    build/navit_matching_quality --seeds 0 --map maps/gb-wls/2026110102-car --center 51.49,-3.19 --radius 12 --trips 72

For each kind of place there is the share of the time on the right street, how many new routes there were although the
driver followed the route, and for the drives that leave the route how long it took until there was a new one: the share
of less than 5 s and the time from the junction, and the same from where the vehicle is 10 m beside the route. The last
line is the time for a position. ``--errors`` shows each wrong position, and ``--traces`` writes the positions in a real
map to a file for other programs.

The program ``navit_search_quality`` tells how good the search for a text is: it tries the searches of a list in a real
map package, and counts how often the right result is the first one, or among the first three or ten. It also shows how
long they take. Run it after each change of the search, and for each region with another kind of address:

.. code-block:: bash

    build/navit_search_quality --package maps/gb-wls/2026110102-car tests/data/search/queries.tsv
    build/navit_search_quality --package maps/gb-wls/2026110102-car --cold --read-delay 670 tests/data/search/queries.tsv

The second one simulates an old SD card with nothing of the file in the memory. That isn't the same as a real board, which
is also slower at everything else. ``--typing 40`` types 40 of the texts letter by letter, ``--minimum 95`` fails if fewer
of the searches without a typing error are right, and ``--show-texts`` shows what was found instead. The words are the ones
of the user and of the package: the list for Wales also has some in German, so ``LC_ALL=de_DE`` finds more of it.

``--package`` can be there several times, then all of them are searched together. ``--results`` writes the first ten results
of each search to a file. So the results before and after a change can be compared, or the ones of a region and of the same
region in two halves: these should be the same.

``tests/data/search/typing_errors.txt`` only has texts with typing errors. After a change of their correction also add
``--every-letter``: it shows what the user sees while the texts are typed, how often the right result disappears again, and
how many texts without an error are searched as something else. There should be nearly none.

``tests/data/search/right_words.txt`` has what is changed by mistake most easily: rare words that are similar to a frequent
one, and cities that aren't in the map.

Options
=======

Add these to the first command, for example ``-DNAVIT_STATIC_PLUGINS=ON``.

``NAVIT_STATIC_PLUGINS``
  Links the core library and all plugins into the programs. Use it with MSVC, and for devices where a single file is
  easier to install.

``NAVIT_ENABLE_TRAFFIC``
  Avoids traffic jams and closed roads. It needs a plugin for the traffic information.

``NAVIT_ENABLE_VALHALLA``
  Builds the plugin for the routing data of map packages, see `Routes with Valhalla`_. Navit gets the routes and the
  street of the position from it.

``NAVIT_ENABLE_PACKAGE_SEARCH``
  On by default: builds the plugin ``map_package`` for the search index of map packages, with the SQLite in
  ``navit/map/package/sqlite``. Without it a package is like one without an index. No C compiler is needed if maps can't be
  installed either.

``NAVIT_ENABLE_DOWNLOADS``
  On by default: Navit can load files from the internet, for the maps. It uses Qt Network, which needs a library for TLS,
  for example OpenSSL. Without the option the core library is built without Qt Network.

  Maps can only be installed if libzstd is there as well, for example from the package ``libzstd-dev``. CMake tells it with
  "Map manager: ON". The signatures are checked with the Monocypher in ``navit/core/monocypher``. Without this, Navit still
  uses the maps that are there.

``NAVIT_ENABLE_SANITIZERS``
  Finds memory errors and undefined behaviour while Navit runs. For GCC and Clang on Linux.

``NAVIT_ENABLE_QUICK3D``
  On by default: Navit can also draw the map with Qt Quick 3D if it is found, with ``"renderer": "quick3d"``. Switch it
  off for builds that are published, the 3D view of the map doesn't need it. Qt Quick 3D and Qt Shader Tools are offered
  under GPLv3 or a commercial licence, and Navit is GPLv2 only, so a published Navit must not contain or need them.
  ``scripts/check_no_quick3d.sh build`` checks a build or a package for them.

Routes with Valhalla
====================

With ``-DNAVIT_ENABLE_VALHALLA=ON``, the first build downloads the sources of Valhalla 3.9.3 and protobuf 21.12 (43 MB)
and compares their SHA-256. Building them takes some minutes and needs up to 200 MB in the build folder, of which 90 MB
stay there. All of this happens only once. ``navit/routing/valhalla/README.md`` describes the plugin, the changes to
Valhalla and the licences.

It needs a generator like Ninja that builds one configuration, and the headers of Boost:

* Debian and Ubuntu: ``libboost-dev``
* MSYS2: ``mingw-w64-ucrt-x86_64-boost``
* vcpkg: the packages in the job ``windows`` of ``.github/workflows/ci.yml``

``NAVIT_VALHALLA_DIR``
  Where the library is built and kept, by default ``valhalla`` in the build folder. Several build folders can use the same
  one, then it is built once for each compiler and its options. Let the first one finish before the next one is configured.
  Old versions in it are never deleted, and the target ``clean`` doesn't delete the finished library either. If the folder
  is deleted, the next build makes the library again.

``NAVIT_VALHALLA_SOURCE_DIR``, ``NAVIT_PROTOBUF_SOURCE_DIR``
  Folders with the sources, for builds without a network connection like the ones of Yocto or a distribution. Nothing is
  downloaded if both are set, and the folders aren't changed. For Valhalla it is the content of
  ``pyvalhalla-3.9.3.tar.gz`` from PyPI or a copy from Git with its submodules, for protobuf the content of
  ``protobuf-cpp-3.21.12.tar.gz``. The version is checked. After a change in one of the folders, delete
  ``NAVIT_VALHALLA_DIR`` to build the library again.

``NAVIT_USE_SYSTEM_PROTOBUF``
  Uses protobuf of the system, if that is version 21 like in Debian 13. Newer versions are refused: they need Abseil, which
  is under the Apache License 2.0, and Navit is GPLv2 only.

To cross-compile, set ``Protobuf_PROTOC_EXECUTABLE`` to a ``protoc`` of version 21.12 for the computer that builds Navit.

``CMAKE_BUILD_PARALLEL_LEVEL`` in the environment limits how many files of the library are compiled at the same time.

Embedded Linux
==============

Build on the device or in a container for its architecture, or cross-compile with the toolchain file of the device's SDK:

.. code-block:: bash

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNAVIT_STATIC_PLUGINS=ON \
          -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain.cmake -DQT_HOST_PATH=/path/to/qt/of/this/computer

``QT_HOST_PATH`` is the Qt of the computer that builds Navit, in the same version as the one of the device.

Measuring the graphics hardware
-------------------------------

The program ``navit_frame_times``, which is built together with the tests, measures how long a device needs to draw the
map with ``"renderer": "gpu"``: at 1280 x 720 and 1920 x 1080 pixels, without smooth edges (0 samples) and with them
(2 and 4 samples), for the view while driving with and without buildings, with a route and at night, for the map from
above, and for all of a long trip without a route, with one and with three to choose from. Use a build of the type
``Release``, and close other programs. It needs a platform with graphics hardware, but nothing is shown:

.. code-block:: bash

    QT_QPA_PLATFORM=eglfs build/navit_frame_times --api gles
    build/navit_frame_times --api vulkan --map germany.bin --center 48.137,11.575

A frame has to take less than 16.7 ms for 60 frames per second. The program waits for the end of each frame, so that
Navit itself can be a bit faster. The last column is the part for copying the finished map to the window. Without
``--map`` it draws a generated town, which is the same one on all devices.

``--flight 20`` measures 20 seconds of a flight over the map instead, which moves, turns and zooms all the time with 60
frames per second. It tells the time for the events between two frames, where the tiles and labels change, and the time for
drawing them. ``--map`` can be a binfile or the folder of a package.

``--drive town`` starts the whole program instead, and drives through the town. ``parked`` stands still, ``jam`` drives
with 5 km/h, and ``motorway`` begins where the route is fast. This one is shown, in a window or on all of the screen
with ``eglfs``. It tells how many pictures of the map and of the window there were in a second, the time between two of
them, how much of one core all threads needed together, and the memory. ``--preset low`` chooses the preset, and
``--performance samples=2`` changes a single value of it, see :doc:`/configuration/advanced`. ``--every 10 --faster 20``
shows the memory every 10 seconds instead, while the vehicle drives 20 times faster, and then with all of the country on
the screen and back in the streets. It must not grow all the time.

**All of it with one command**: ``--report`` measures the table of the frames and the drives with each preset. It takes
about ten minutes and writes the table to the standard output. This is how to use it on a Raspberry Pi 4 or 5. Stop the
desktop before, because ``eglfs`` needs the screen for itself, and watch the temperature: a hot board gets slower.

.. code-block:: bash

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build --target navit_frame_times
    sudo systemctl isolate multi-user.target
    vcgencmd measure_temp
    QT_QPA_PLATFORM=eglfs build/navit_frame_times --report --api gles | tee report.txt
    QT_QPA_PLATFORM=eglfs build/navit_frame_times --report --api gles \
        --map gb-wls/2026110101-car --center 51.4816,-3.1791 --to 51.5180,-3.2300 | tee cardiff.txt
    vcgencmd get_throttled

The first call draws a generated town and needs no map. The second one uses a map and a route on it. The motorway is the
part of the route where it is fast, so that needs another route, for example ``--drive motorway --center 51.5090,-3.3180
--to 51.6700,-3.9300``. ``get_throttled`` should still say ``0x0``, the board was too hot or had too little power
otherwise.

With ``eglfs`` the window of the drives is always as large as the screen, and the table tells its real size. To compare
the drives at 1280x720 and 1920x1080, set the resolution of the screen, for example with ``{"outputs": [{"name": "HDMI1",
"mode": "1280x720"}]}`` in a file whose path is in ``QT_QPA_EGLFS_KMS_CONFIG``. The table of the frames has both sizes
in any case, because they aren't shown.

The last line tells which preset Navit chooses for this device with ``auto``, and why.

What the results mean for the choice of the preset:

* **driving, 95 %** has to be shorter than a picture is visible, with about a third of it left for the rest of the user
  interface: 22 ms for 30 pictures per second and 11 ms for 60. Take the most samples that fit. If even 0 samples don't
  fit without buildings, the resolution of the screen is too high for the device.
* **copy** is the part that doesn't depend on what is on the map. If it is most of the time, fewer details don't help.
* **pictures of the map per second** should be the limit of the preset, and ``95 %`` of the time between two pictures close
  to ``half``. If it is twice as long, some pictures are late.
* **parked** and **covered** should have no pictures of the map, and nearly no work for the processor.
* **memory, at most** shows whether the preset fits into the device, together with the system and everything else on it.

Navit chooses the preset with ``choose_preset()`` in ``navit/core/performance.cpp``. The limits in there are assumptions,
because they haven't been measured on such boards yet.

The graphics card of a computer can be tested, too. These tests draw the map with all interfaces that are available and
skip the others. They compare ``"gpu"`` with ``"quick3d"`` if both are there. Set the environment
variable ``NAVIT_TEST_GPU`` to the names of some interfaces to use only these. Then the tests fail if one of them isn't
available. The names are ``d3d11``, ``opengl``, ``gles`` and ``vulkan``, on Windows also ``d3d12`` and ``removable`` for
the tests with a lost device:

.. code-block:: bash

    ctest --test-dir build -R "map_renderer|map_view|renderer3d"
    NAVIT_TEST_GPU=opengl,vulkan ctest --test-dir build -R "map_renderer|map_view|renderer3d"
