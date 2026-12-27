The search knows words with a special meaning, like "petrol station", "near" or "St". They are in the folder ``search`` beside ``navit.json``, one file for each language:

* ``en.json``, ``cy.json``, ``de.json``: the words. The language of the user, the ones of the maps and English are used together. A language without a file is no problem.
* ``common.json``: what the categories are, and how postcodes look.

You can add a language, or change the words of one: put the file into the folder ``search`` in one of the folders above. It is used instead of the one that comes with Navit, so copy that one first. Capital letters and accents don't matter. Everything can be left out.

.. code-block:: json

  {
    "abbreviations": {"st": ["street", "saint"]},
    "endings": {"str": "straße"},
    "letters": {"ue": "u"},
    "small_words": ["the", "of"],
    "near": ["near", "next to"],
    "near_me": ["nearby", "around me"],
    "open_now": ["open now"],
    "always_open": ["24 hours"],
    "streets": ["road", "street"],
    "units": ["flat"],
    "countries": {"GB": ["UK", "Great Britain"]},
    "categories": {"fuel": ["petrol station", "diesel"]}
  }

* **abbreviations**: a short word and what it can mean. Both are found, no matter which one was typed.
* **endings**: the same for the end of a word: "Hauptstr" is "Hauptstraße".
* **letters**: other ways to type a letter: "Muenchen" is "München", which is "munchen" without the accent.
* **small_words**: they can be left out if there are other words.
* **near**: they stand between what is searched for and a place, like in "parking near Tenby".
* **near_me**: they stand for the place where you are.
* **open_now**, **always_open**: only places that are open now, or day and night.
* **streets**: a category beside such a word is the name of a street: "Station Road" isn't a station.
* **units**: the number behind them isn't the one of the house, like in "flat 2, 14 High Street".
* **countries**: other names of a country, by its code of two letters. The name of the country of a map can be left out,
  like the one of its region: "Cardiff, Wales, UK" is Cardiff. The real names are known without this.
* **categories**: what the categories of ``common.json`` are called.

In ``common.json`` a category has an ``id``, its ``tags`` in OpenStreetMap for map packages, and its ``items``, which are the types for other maps. With ``"open_first": true`` the places that are closed now come after the others, that is for what is needed at once like petrol stations. The first ones in the list are the most important ones. A postcode has two regular expressions: ``whole`` finds a complete one, its parts are groups. ``part`` is for one that isn't complete, and ``rest`` is the number of characters that a complete one has after the first group.

The buttons for places nearby, like petrol stations, are the first ten categories. One that no map package has isn't there, other maps can't tell what they have. In the area of a map package the list has the closest places with these tags, up to 50 km away. Car parks with a name, a fee or public access come before others at a similar distance. Everywhere else it has the items of the other maps.

If something in a file can't be used, there is a message in the log, and everything else works.
