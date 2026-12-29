======================
Programming guidelines
======================

NAVIT is a team-project, thus a lot of coders are working on it's development and code base.
To get a unified coding style and make it easier for everybody to work with parts, that someone else wrote, we tried to specify the formatting of our source and how we deal with third party modules as following.

Enforced guidelines via CircleCI
================================

The 1st step of the checks enforced after a PR is created or updated is what we call "sanity checks".
Those enforce the coding style for our C++ and Java files. During this phase we have several steps:
 * verification that the modified files don't contain trailing spaces.
   You can use `sed 's/\s*$//' -i "$f"` if you want to clean your files before pushing your PR.
 * verification that the style of our C++ code is respected using `astyle`
   (to the exception of the folder `navit/traffic/permanentrestrictions/`).
   You can use the following command on the files you are modifying (replacing `$f` by your file name):
   `astyle --indent=spaces=4 --style=attach -n --max-code-length=120 -xf -xh "${f}"`
 * verification that the style of our Java code follows our standards using `./gradlew checkstyleMain`

.. note::

  When you submit a PR make sure your branch is up-to-date with the trunk branch to avoid having checks on files you did
  not modified.

Coding Style
============

We try to follow those simple rules:
 * indentation is done using 4 spaces
 * the return type of a function is specified on the same line as the function name
 * the open brackets should be at the end of the line (on the same line as the function name or the if/for/while statement)
 * out line length is of 120 characters

To help us keeping a coherent indentation, we use astyle on C++ and java files. Usage example:

.. code-block:: C

  astyle --indent=spaces=4 --style=attach -n --max-code-length=120 -xf -xh my_file.cpp


.. note::

  Because of the bug: [https://sourceforge.net/p/astyle/bugs/230/](https://sourceforge.net/p/astyle/bugs/230/) on astyle,
  we cannot rely on astyle to handle properly the line length of 120 characters that we choose.
  It would be recommended to set that line length in the editor you are using.

Character encoding and line breaks
----------------------------------

All non-ascii-strings must be utf-8 encoded. Line breaks consist of a linefeed (no carriage return).

C++ standard
------------

Navit is written in C++20, there is no C code. The compiler warns about casts and null pointers in the style of C, please don't add new ones.

Use of libraries
----------------

 * Navit uses Qt 6 and the C++ standard library. New code should use these, and not add other libraries without a discussion.
 * Navit doesn't use GLib, and it has no C code any more. Memory belongs to containers and smart pointers, `new`, `delete`, `malloc()` and `free()` aren't needed.

Comments
--------

General guidelines
``````````````````

 * Comments for the entire `file` and `classes/structs/methods/functions` is the `'minimum requirement`'. Examples see below.
 * Please comment your code in a significant and reasonable way.
 * A quick description of (complicated) algorithms makes it easier for other developers and helps them to save a lot of time.
 * Please add a doxygen description for all function you should add. You are we1come to add it too to older functions. Doxygen result can be found `there <http://doxygen.navit-project.org>`_

Example :

.. code-block:: C

  /**
  * @brief Change the current zoom level, zooming closer to the ground.
  *
  * This sentence starts the "detailed" description (because this is a new
  * paragraph).
  *
  * @param navit The navit instance
  * @param factor The zoom factor, usually 2
  * @param p The invariant point (if set to NULL, default to center)
  * @returns nothing
  */
  void navit_zoom_in(NavitHandlethis_, int factor, struct point *p)

Templates
`````````

This is an example how you could (should) comment your files and functions. If you have any suggestions for improvement, please feel free to [[Talk:Programming_guidelines|discuss]] them with us. These templates should be doxygen-conform - if not, please correct them. A more comprehensive overview of possible documentation can be found `here <http://www.stack.nl/~dimitri/doxygen/manual.html>`_.

Files
'''''

.. code-block:: C

  /** @file can.cpp
   * @brief CAN-Camera Framework :: CAN container class and high level functions
   *
   * Some documentation regarding this file.
   *
   * @Author Stefan Klumpp <sk@....>
   * @date 2008
   */
  <include "can.h">
  .
  .
  .

Classes/Structs/Functions/Methods
'''''''''''''''''''''''''''''''''


.. code-block:: C

  /**
   * @brief A short description of this function
   *
   * A lot more of documentation regarding this function.
   * @param raw_data Some string to pass to the function
   * @return Nothing
   */

  void CanData::processData(string &raw_data) {
  .
  .
  .
  }


Languages that are written from right to left
---------------------------------------------

The translation of ``QT_LAYOUT_DIRECTION`` in ``po/`` decides about the direction of the user interface. It is ``RTL`` for Arabic, Hebrew, Persian, Urdu and Sorani Kurdish, and all others have none. Everything is mirrored then, except what is about the road: the map, maneuver arrows, lanes, road signs and warning signs. The mirroring is switched on in ``mainWindow.qml`` and in ``ClusterView.qml`` for everything in them.

* Anchors, rows, grids and layouts are mirrored by themselves, also the names of margins: ``anchors.leftMargin`` is at the right then. An ``x`` isn't. Items that need one use ``Theme.placed()`` with the distance from the edge where the reading begins, and animations change that distance.
* A text is a ``PlainText``. ``Text.AlignLeft`` is the edge where the reading begins, whatever language the text itself has.
* A name from a map can have another direction than the sentence around it, and would change the order of the numbers and brackets beside it. Whoever joins texts for the screen uses ``ShownText::isolated()`` and ``ShownText::joined()`` of ``core/shown_text.h``, or ``Theme.isolated()`` and ``Theme.joined()`` in QML. They add invisible characters, so they must never be used for something that is saved, searched, spoken, or given to another program.
* An icon that points along the text, like the arrow to go back, has to be in the list in ``icon.cpp``.

``test_screens_mirrored`` looks at all pages, set ``NAVIT_TEST_SCREENSHOTS`` to a folder to see them.

Java standards
--------------

For the Java code we follow the Google coding conventions from Google Java Style that can be found at `<https://google.github.io/styleguide/javaguide.html>`_.

This style is enforced by using Checkstyle. Its definition file can be found at the root of the repository:
`checkstyle.xml <https://github.com/navit-gps/navit/blob/trunk/checkstyle.xml>`_

.. note::

  Checkstyle 8.25 minimum is required if you want to run checkstyle without using gradle.

Please add yourself to the list of authors, if you make a significant change.
