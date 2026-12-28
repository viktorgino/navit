The numbers of roads are on shields that look like the ones beside the road, for example blue for a motorway in Britain and a red, white and blue shield for an Interstate. ``navit_road_shields.json`` says how they look like. Copy it to one of the folders above to change it or to add a country.

.. code-block:: json

  {
    "styles": {
      "neutral": { "background": "#f4f4f2", "text": "#262b31", "border": "#8a929c" },
      "blue": { "background": "#005ca8", "text": "#ffffff" },
      "autobahn": { "shape": "hexagon", "background": "#005ca8", "text": "#ffffff" }
    },
    "rules": [
      { "network": "gb:motorway", "style": "blue" },
      { "network": "BAB", "number": "A#", "only_number": true, "style": "autobahn" },
      { "number": "A#(M)", "style": "blue" },
      { "number": "M#", "roads": ["motorway"], "areas": [[-5.4, 49.9, 1.4, 61]], "style": "blue" }
    ]
  }

**styles** are the shields:

* **shape**: ``rectangle``, ``hexagon``, ``ellipse``, ``octagon``, ``interstate`` or ``badge``. It is a rectangle without it.
* **background**, **text** and **border**: the colours. The border has the colour of the text without one. All of them are a bit darker at night.
* **top**: the colour of the upper part, if it is another one.

``neutral`` is the shield for all roads without a rule that fits. It should belong to no country, because a wrong shield is worse than one that says nothing.

**rules** are tried one after the other for each number, the first one that fits is used. Everything that a rule has must fit:

* **network**: what the map says about the number, like the ``network`` of the route relations of OpenStreetMap. In Britain, where numbers have no relations, it is ``gb:motorway``, ``gb:primary-route``, ``gb:a-road`` or ``gb:b-road``. A rule with a network is only used for maps that know it, and a rule without one only for maps that don't, like the ones for ``binfile``. Such a rule needs a number.
* **number**: the number without its spaces.
* **roads**: ``motorway``, ``trunk``, ``primary`` or ``other``.
* **areas**: a list of rectangles, the road has to be in one of them. Each one is ``[west, south, east, north]`` in degrees. This is where the road is, not the vehicle.
* **style**: the name of the shield.
* **only_number**: ``true`` if the letters before the number aren't on the shield, like for ``A 7`` in Germany.

In ``network`` and ``number`` a ``#`` is a number with or without a letter after it, a ``?`` is one capital letter and a ``*`` is any text.

A road with several numbers has up to three shields side by side. If there is a mistake in the file, a message is logged and the shields that are a part of the program are used.
