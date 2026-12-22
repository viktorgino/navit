==============
Building Navit
==============

Navit is written in C++20 and uses Qt 6. The same steps work on Linux, Windows and embedded Linux.

Dependencies
============

Required:

* CMake 3.21 or newer, and Ninja or another build tool
* A compiler with C++20: GCC, Clang or MSVC 2022
* Qt 6 with the modules Core, Gui, Network, Quick and Svg. The automated builds use Qt 6.9.1.
* zlib

Optional, CMake uses them if they are installed:

* Qt Quick 3D: the map with a 3D view. Without it, Navit draws the map in 2D.
* Qt Positioning: the position from the operating system
* Qt TextToSpeech: spoken directions
* Qt Linguist Tools: the translations
* Qt Test: the automated tests
* liblzma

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

Measuring
=========

The program ``navit_benchmark``, which is built together with the tests, measures how long some parts of Navit take and
how much memory they allocate. Use a build of the type ``Release`` or ``RelWithDebInfo``:

.. code-block:: bash

    build/navit_benchmark --output before.json
    build/navit_benchmark --filter gps_fix/router

It writes JSON, so that the results of two versions or of two computers can be compared. ``--list`` shows what can be
measured. The test ``benchmark`` only checks that the program works.

Options
=======

Add these to the first command, for example ``-DNAVIT_STATIC_PLUGINS=ON``.

``NAVIT_STATIC_PLUGINS``
  Links the core library and all plugins into the programs. Use it with MSVC, and for devices where a single file is
  easier to install.

``NAVIT_ENABLE_TRAFFIC``
  Avoids traffic jams and closed roads. It needs a plugin for the traffic information.

``NAVIT_ENABLE_SANITIZERS``
  Finds memory errors and undefined behaviour while Navit runs. For GCC and Clang on Linux.

Embedded Linux
==============

Build on the device or in a container for its architecture, or cross-compile with the toolchain file of the device's SDK:

.. code-block:: bash

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNAVIT_STATIC_PLUGINS=ON \
          -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain.cmake -DQT_HOST_PATH=/path/to/qt/of/this/computer

``QT_HOST_PATH`` is the Qt of the computer that builds Navit, in the same version as the one of the device.
