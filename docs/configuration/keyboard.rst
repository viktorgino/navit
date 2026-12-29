A device with a touch screen but without a window system, like a Raspberry Pi with EGLFS, has no keyboard on its screen. Navit has one of its own for it:

.. code-block:: json

  "on_screen_keyboard": "auto",
  "keyboard_layout": "auto"

* **on_screen_keyboard**: ``auto`` shows it if Qt draws on the screen without a window system (``eglfs``, ``linuxfb`` or ``vkkhrdisplay``) and no other keyboard was chosen with ``QT_IM_MODULE`` or ``QT_IM_MODULES``. Windows, Android and a desktop have their own one, so nothing changes there. ``on`` always shows it, also beside the one of the system, and ``off`` never does. The default is ``auto``.
* **keyboard_layout**: ``qwerty``, ``qwertz``, ``azerty``, ``hebrew``, ``arabic``, ``persian``, or the name of your own layout. ``auto`` is the one for the language of the user interface and the country of the user (``fr_CA`` has ``qwerty``, ``fr`` has ``azerty``), or ``qwerty`` if there is none for it. This is the default.

The keys are there while a text field is used. A key with an arrow hides them, and so does moving the list of the results. Only a touch of the field brings them back, or another field. A real keyboard can be used at the same time. There are no capital letters and no accents, because the search doesn't need them. ``hebrew``, ``arabic`` and ``persian`` have a page with Latin letters, too: the key ``abc`` opens it. While driving nothing can be typed, see ``driving_restrictions``.

Each layout is a file ``navit_keyboard_<name>.json``. To add one, or to change one, put it into one of the folders above. This is a small one:

.. code-block:: json

  {
    "name": "Example",
    "languages": ["xx", "de_CH"],
    "pages": [
      {
        "name": "letters",
        "rows": [
          ["a", "b", "c", "ch"],
          [{"gap": 1}, {"text": "ä", "label": "ae"}, {"action": "backspace", "width": 1.5}],
          [{"page": "numbers", "label": "123"}, {"text": " ", "width": 3}, {"action": "enter"}, {"action": "hide"}]
        ]
      },
      {
        "name": "numbers",
        "numbers": true,
        "rows": [["1", "2", "3"], [{"page": "letters", "label": "abc"}]]
      }
    ]
  }

* **languages**: the layout is the default for them. ``de_CH`` is only for one country and comes before ``de``.
* **pages**: up to 10. The first one is there at the beginning. Each one needs a **name** of its own. The one with **numbers** is there first where a number is typed, like the one of a house.
* **rows**: up to 6 on a page, with up to 20 keys. They are drawn from left to right in the order of the file, also for a language that is written from right to left. The keys of the widest row fill the screen, and the other rows are centered.

A key is a text, which is what it types, or an object:

* **text**: what it types, up to 8 characters
* **page**: the name of the page that it opens
* **action**: ``backspace``, ``enter`` or ``hide``. ``enter`` opens the best result.
* **label**: what is written on it, if that isn't the text
* **width**: from 0.5 to 10, a usual key has 1

It has exactly one of **text**, **page** and **action**. An object with a **gap** is a free space of this width.

If a file can't be used there is a message in the log, and ``qwerty`` is used instead.
