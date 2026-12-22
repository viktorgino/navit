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

* Qt Quick 3D: the map with a 3D view. Without it, Navit draws the map in 2D. See ``NAVIT_ENABLE_QUICK3D``.
* Qt Shader Tools and the private headers of Qt Gui, with Qt 6.7 or newer: the map with a 3D view, drawn by Navit itself.
  Only the program ``qsb`` of Qt Shader Tools is used, and only during the build. Choose it with ``"renderer": "gpu"``, it
  isn't finished yet.
* Qt Positioning: the position from the operating system
* Qt TextToSpeech: spoken directions
* Qt Multimedia: the sound of the speed warning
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

``test_screens`` shows all screens of the user interface in several sizes, by day and night. It saves them as pictures if
``NAVIT_TEST_SCREENSHOTS`` is set to a folder. Compare them before and after a change of the interface:

.. code-block:: sh

    NAVIT_TEST_SCREENSHOTS=before build/test_screens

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

``NAVIT_ENABLE_QUICK3D``
  On by default: Navit uses Qt Quick 3D if it is found. Switch it off for builds that are published. Qt Quick 3D and
  Qt Shader Tools are offered under GPLv3 or a commercial licence, and Navit is GPLv2 only, so a published Navit must
  not contain or need them. ``scripts/check_no_quick3d.sh build`` checks a build or a package for them. Without the
  option, Navit draws the map in 2D.

Embedded Linux
==============

Build on the device or in a container for its architecture, or cross-compile with the toolchain file of the device's SDK:

.. code-block:: bash

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNAVIT_STATIC_PLUGINS=ON \
          -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain.cmake -DQT_HOST_PATH=/path/to/qt/of/this/computer

``QT_HOST_PATH`` is the Qt of the computer that builds Navit, in the same version as the one of the device.
