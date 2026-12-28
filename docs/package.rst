Map packages
------------

A map package is a folder with everything for one region, for example Wales. Its format is called Waypack:

============================== ===================================================================
File                           Content
============================== ===================================================================
``manifest.json``              What the package is, and which files belong to it
``tiles.pmtiles``              The map for drawing, see `Vector tiles (PMTiles)`_. A package without it can't be used.
``search.sqlite``              An index for the search
``routing.tar``                Data for the calculation of routes. Its streets are also used for the position.
============================== ===================================================================

The path of the folder is enough, Navit finds the files in it:

.. code-block:: json

  "mapsets": [
      {"maps": [
          {"type": "package", "data": "$HOME/maps/gb-wls/2026110101-car"},
          {"type": "package", "data": "$HOME/maps/gb-eng/2026110101-car"}
      ]}
  ]

The plugin ``map_pmtiles`` has to be in the list ``plugins``, and ``map_package`` for the search. The page **Maps in use** in the settings shows the name of the region.

**A package is drawn, shows on which street you are, has routes, and can be searched.** There is one field for everything:
towns, streets with a house number, postcodes, names of places, kinds of places like "petrol station near Tenby", and
latitude and longitude. A tap on a result shows it on the map, the arrow in its row shows the route to it. While you drive
there is no field, but what was found before can still be used, and each tap shows the route.

If nothing has all of your words, Navit corrects typing errors or leaves out a word. A line above the results tells what it
has searched for, and the button beside it searches for exactly what you have typed. A place outside of your packages can
become another one like this: with only Wales, "glasgow" finds Glasgoed. So Enter opens the first result at once only if
nothing was changed.

For a kind of place, the title above the results opens the list with all of them. The distances in both are the ones from
the place in the title: from your vehicle if it says "nearby", or from the middle of the map if you have moved the map.

This list and the ones of the buttons have the places of all packages nearby, the closest one first, also if you are outside
of all of them. If there is a binfile too, its places are only used where no package is, up to 15 km away. Reading it takes
longer, so what is closer than the border comes first.

**With a route, the lists for a kind of place have the places along it**: the switch "Along the route" above the list goes
back to the ones around you. A name that you have typed has a row "Along the route" above its results.

* The places are at most 5 km from the part of the route that is still ahead, or 2 km in towns, and the next one is the first.
  The rest of the way is divided into sections, short ones at the beginning, and the list has the best place of each. So there
  is also a petrol station for later, and not ten in the first town. What is behind you is only in the list of the places
  around you, and a place that is a stop already isn't offered again.
* "+4 min" is how much longer the trip takes with a stop there, without the time that you spend. It is calculated with the
  same options as the route, so a service area on the other side of a motorway has the way over the next junctions. Less than
  half a minute is "On the way". "about +4 min" is only an estimate, for maps whose routes take long to calculate.
  If you have chosen another route than the usual one, the time is for this route.
* While you drive, the list goes on with you: the distances and times change, and when you have passed the exit to a place,
  its detour is calculated again. If you would have to go back for it, it disappears.
* The plus in the row makes a stop of the place, between the other stops where it fits. While driving, a tap on the row does it.
  The button "Add stop" on the card of a place near the route does the same. "Choose the order of the stops" behind "More" is
  for another position. The overview of the route shows the stops with their numbers.
* Some places are far away from the next street, for example mountains. They can be stops too, the route ends at the closest
  street. A petrol station like this has "No way there" in the list instead, and can't be tapped while driving.

**A street with house numbers** opens a page with all of them. The numbers are in their order: 1, 2, 2a, 10, 12-14, and names
like "Flat 1" are at the end. What you type there leaves only the numbers that fit: 12 is also in 10-14, and can become 120.
Entries like "13 & 15", "1 to 8" or "51-49" are understood as well.

* If the map doesn't have a number, the page says so and offers the closest one on the same side of the street, where the
  numbers are even or odd as well. 30 isn't one of the houses with 29-31, that is the other side. The position of a number
  with a ``~`` is only estimated from its neighbours, and its card says "Approximate".
* The numbers come from all parts of the street in this town, and also from another package if the street goes over the
  border. What has another name on its signs is another street, also if both share an older name. If two houses have the same
  number, their postcode or district is below it.
* The arrow beside the street goes to its middle without asking for a number, and so does "Middle of the street" on the page.
* While driving there is no such page, every tap shows the route.

The card of a street without house numbers says "No house numbers in the map", but only if all maps nearby could be read.
On the page it is the same: if a package nearby can't be searched, or if too many streets are around, it says that numbers can
be missing.

**Several packages are searched together**, and their results are in one list with the best ones first:

* Words are only corrected or left out if no package has something with all of them. A town can be in one package, and what
  you search near it in another one.
* What is close to a border is in both packages, but only once in the results. It comes from the package that has it in its
  ``area``.
* With the name of a region at the end, like "newport, wales", a town, a street or another place with this name in
  another region is left out. If the region doesn't have such a town but another one does, that one is still found:
  "chester, wales" is the city, and not only the Chester Roads in Wales.
* The package with your vehicle is asked first, and then the closest ones. If one can't be read, or is too slow, a line
  below the results tells its name, and the others are still searched.

Up to two of your favourites and last destinations whose name has the words that you typed are results too, with a bookmark or
a clock. They come first unless something else fits much better. If the place itself was found as well, only your favourite
is in the list.

You can also search **step by step**: country, town, street and number. The button with the list on the first page of the
search does that, and so does the last row of the results, which goes on with the same text. It is of help if a street is
in many towns, or if you only know a part of its name. Typing errors, other languages and abbreviations are no problem there
either. A town can also be a village, a hamlet or a district. If the map doesn't have the street or the number, one tap
brings you to the town or the street.

The steps search all of your packages at once, and the other maps, like a binfile: these can only be searched like this. A
town in the area of a package is only searched there, so it isn't in the list twice. With both kinds of maps the row with
the steps is the first one if your vehicle and the part of the map on the screen are outside of all packages. If you only
want to use the package, switch the binfile off in the settings, or with ``"enabled": false`` in ``navit.json``.

Routes
~~~~~~
They need ``routing.tar``, and the plugin ``routing_valhalla`` in the list ``plugins``. That is only there if Navit was
built with it, see `Routes with Valhalla`_.

A route is calculated with a package if the start, the destination and all stops are in its ``area``, and if the
``profiles`` in its manifest have this kind of vehicle. Otherwise Navit uses the binfiles, a route is never put together
from both. They are also used if the package has all places but no route, and their way leads out of the ``area``: for example
if the next exit of a motorway is behind the border. A way inside of the ``area`` isn't used, the package has it too and there
is a reason why it isn't allowed. A binfile isn't used either if the closest street that it has is more than 1 km away from a place that is only
in a package: the way to it would be a wrong one.

If there is no route, Navit says what is missing and what helps: the vehicle, a stop or the destination is in no
installed map, they are in different ones, or the map is switched off, damaged or has no routes for this vehicle.

What happens when the vehicle leaves the route:

* The last route stays until there is a new one. If the maps have none from here, there are no instructions and no time of
  arrival, only the reason. The next try comes after 100 m, or when a map is switched on. If the driver comes back to the
  last route, it goes on.
* It is the same if a map is switched off, deleted or replaced, or if the driver wants to avoid something else then: he
  keeps the last route, also over its stops, and there is a note that no other one was found.
* If the vehicle doesn't follow the new routes either, the next ones come later and later, at most each 1000 m. That is so
  in a car park, in a street that isn't in the map, or if the driver doesn't want to turn around. As soon as it is in a
  street that Navit knows, or takes another direction, there is a new route at once.
* If the driver goes on in a known street instead of turning around, Navit checks each 50 m whether that has become the
  better way. He only gets to know it if it has.
* The streets of a package can go on a bit behind its ``area``. On them there is still a route. If a motorway
  leaves the ``area``, Navit says that there is no route instead of telling the driver to turn around, unless a binfile
  has the whole way.

The routes don't know anything about the traffic yet: jams don't change the way or the arrival time, and a closed street
isn't avoided. The arrival time is the one of an empty street, with bends, junctions and traffic lights. Where the map has no
speed limit, it is a guess for the kind of street.

Some streets are closed at certain hours, or only open for residents, for destinations or with a permit:

* Navit goes around them if the vehicle would get there in these hours, or a minute before or after them. It counts when it
  is there, not when it starts. At other hours they are streets like all others.
* If the way through such a street is much faster (2 minutes and 10 %), it is offered below the other routes with a note like
  "No through traffic 07:00–19:00". It is only used if the driver chooses it, then also for new routes on the way. Streets
  that are closed for everybody aren't offered, for example in front of a school.
* A destination, a stop or a start in such a street can always be reached. If a place behind it has no other way, the route
  has the note.
* If the hours begin while the vehicle is on its way and it would be late, there is a new route in time, and Navit tells it
  once. The same happens if the vehicle is faster than expected and would get there before the hours end. The way through
  the street is offered below the new route then.
* A pedestrian zone that is only open for deliveries at certain hours is never used for through traffic. For other streets
  the package doesn't tell deliveries from everybody else, so they can be used in these hours.
* The local time comes from ``timezones`` and the clock of the device. If the clock is wrong, for example on a board without a
  battery, or if there is no zone, the streets count as closed at all hours, and the note has no hours.
* The package doesn't tell public holidays, one-way streets that change their direction at certain hours, or why a street is
  closed. So the note doesn't say whether it is about a permit.

Signs and lanes
~~~~~~~~~~~~~~~
Below the next instruction is what the sign at this place says, if ``routing.tar`` has it: the number of the exit or the
junction, up to two road numbers and up to three towns. If there are more on the sign, the ones that you get to later on the
route come first, then those that are first on the sign. They are shown as they are in OpenStreetMap, also if somebody has
written a road number into the name of a town. The colours are the ones of the country for that kind of road. The table is
in ``navit/core/road_signs.cpp``, and has 11 countries so far. Signs in others are dark grey.

Below it are the lanes, from left to right. The right ones have a coloured field with a line below it. If more than one is right,
only the ones that also suit the next junction have that, the others only have a bright arrow.

* They come at the same time as the announcement that is near, see ``announce_times`` in :doc:`configuration/index`, and are
  gone behind the junction. If there is another turn before it, they come after that one.
* They are also shown where you only go on, if one of the lanes leads somewhere else there. But not if the next turn is
  within a kilometre after it (or within the distance of its first announcement) to the side where the lanes are wrong: below
  "take the exit on the left" everybody would believe that the left lanes are wrong for this exit.
* **If the arrows in the map don't fit the roads, there are no lanes.** For example if you have to turn right and no arrow
  points there, or if there are more arrows than lanes. A wrong lane would be worse than none.
* Many junctions have no lanes in OpenStreetMap, above all exits of motorways. Navit doesn't guess them.
* Up to 8 lanes are shown, a number beside them tells how many are left out. The right ones are always there.
* Lanes that are only for buses can't be told from others, ``routing.tar`` doesn't say so.
* There are none for bicycles and pedestrians.

A binfile knows less. There is only the number of an exit if it is exactly where the slip road begins, and the towns, all
in dark grey. It has no lanes, and the numbers of the roads on the sign can't be told from the one of the slip road.

The current street
~~~~~~~~~~~~~~~~~~
The name of the current street, its speed limit and the traffic information need the streets of ``routing.tar``, and
the plugin ``routing_valhalla``. Without it a package is only drawn.

If there are other maps too, the streets are only taken from one of them at the same time:

* On the way to a destination it is the map of the route, because the route only knows its own streets.
* Otherwise it is the package in whose ``area`` the vehicle is, but only if the ``profiles`` in its manifest have this
  kind of vehicle. The data for cars has almost no paths, so for a bicycle the binfile is better.
* Otherwise it is the binfile, and if there is none any package that has something there.

A package is still used up to 30 m behind the border of its ``area``. Otherwise the street would change all the time if
somebody drives along it.

Navit chooses again every 500 m, at the border of an ``area``, when there is another route or another vehicle profile, and
when a map is switched on or off. Traffic information is looked up in all of them.

A street can have a European number like "E 30" beside its own one. Only the own one is shown then.

A place on the map
~~~~~~~~~~~~~~~~~~
**Tap on the symbol or the name of a place** to open its card, the same one as from the search: what it is, its address,
whether it is open (see `Opening hours`_), phone, website, the price of a car park and what a charging station has (see
`Charging and fuel`_). A pin marks it. The finger can be
up to 6 mm away from the middle of the symbol on a 7-inch screen with 800x480 pixels. A tap beside all symbols shows the
buttons of the map, and closes a card that is open.

* **While driving a tap shows the route to the place at once.** "Start" goes there. "Cancel" goes back to your trip with all of
  its stops, but without the ones that you have passed in the meantime. The route that you had chosen is there again at once.
  If you have left it in the meantime, there is a new one.
* **If you add a stop, the route that you have chosen stays**, only the way around the stop is new. If that isn't possible, for
  example because the stop is far away, you get the usual route, and it says "Not the way that you had chosen".
* **Hold a finger on the symbol while driving** for its card, for example to add the place as a stop. If you hold it anywhere
  else, or while you are parked, the card has the address of that position.
* On the page with the routes only a tap right on a symbol opens its card. Beside it, the tap chooses a route.
* A symbol without a name only has a card if somebody would go there, like a car park or toilets.

The details come from ``search.sqlite``, with the plugin ``map_package``. The place in it needs the same name and the same
kind, and is at most 50 m away. A place without a name, like many car parks, is at most 10 m away and belongs to no other
symbol. If there is none, or if you only have a binfile, the card has the name, the kind and the closest street. So it never
shows the opening hours or the price of another place. A car park that isn't for everybody says so if ``search.sqlite`` has it.

This works with the renderers that draw with the graphics card. The other one doesn't know what is below the finger: a tap
always shows the buttons of the map, and holding a finger shows the address.

The address of a place
~~~~~~~~~~~~~~~~~~~~~~
The address of a place that was touched on the map comes from ``search.sqlite``, with the plugin ``map_package``, and
from the tiles. A house number within 15 m comes first, with the street that it belongs to. Otherwise it is the closest
street with a name, up to 500 m away. The town is the one that the place belongs to most likely, by the distance to its
middle and its size.

* If the number of the closest house is only estimated, there is the street without a number.
* A district whose town is far away is shown without it. At the border of a region the right town can be missing in the
  package, and the file has the closest other one then.
* If ``search.sqlite`` can't be used, or the plugin is missing, there is still the street and the town from the tiles,
  but no house number.

The names of the streets come from the tiles, and from ``routing.tar`` if Navit was built with Valhalla. Without that, a
street has no name in an address if it has none on the map.

If there are other maps too, or several packages, the address always comes from a single one of them (all maps that aren't
packages count as one):

* the one that knows most: a house number is better than a street, and a street is better than a town
* if they know equally much, the package that has the place in its ``area``, unless the house or street of the other one is
  more than 10 m closer
* if no package has the place in its ``area``, the one with the closest house, street or town.

At a border, a map that doesn't have the place could give the name of a village on the other side. So if a package has the
place in its ``area``, the others only count if they have a house or a street right there (up to 100 m away), or a street
that is further away in the same town.

Several packages
~~~~~~~~~~~~~~~~
All packages together are drawn like one map. The tiles at the border of two regions can be in both of them:

* If the manifest of a package says ``"edge": "complete"``, these tiles also have what is on the other side of the border.
  Only one package is drawn there then: a complete one before one that isn't, and the newest one of several complete ones.
  This is only true for tiles that touch the ``area`` of the package. If it has others, they are drawn like the ones of
  a package that isn't complete.
* If all of them have ``"edge": "cut"``, something is missing in each of them, so they are drawn on top of each other.
* If a tile of a complete package is damaged, the one of another package is drawn.

Between two packages a gap of up to about 100 m is filled with the colour of land, because the outlines are simplified and
don't fit exactly.

A package beside other maps
~~~~~~~~~~~~~~~~~~~~~~~~~~~
In its ``area`` a package knows what is land and what is sea. What is around it depends on the other maps:

* Without a binfile, places outside of all packages have a colour of their own. It is a grey, ``no_map_color`` of the layout,
  see `Layout Options`_. It means that there is no map, not that there is no street.
* With a binfile, that one is drawn there. It doesn't tell where its region ends: it has squares of sea everywhere else. So
  the grey isn't used then, and a country without a map looks like sea.
* In the ``area`` of a package nothing of the binfile is drawn, and it isn't read if the ``area`` has everything that is on the
  screen. At the border both are drawn.
* If the package has no tiles for a place or for a level of detail, or if they are damaged, the binfile is drawn there.
* A binfile that isn't the map of a region is drawn above the packages, and the places around them stay grey. That is one
  without towns, streets and sea, for example with height lines or with places of your own.

If there are several packages of the same region, only the one with the newest data is used. The path can have wildcards:
``$HOME/maps/*/*`` finds the packages of all regions, and the newest build of each of them is used. Folders without a
manifest, and the ones that end with ``.part`` or ``.old``, are left out then. The folder with all packages is enough as
well, see `Installing maps`_.

If something is wrong
~~~~~~~~~~~~~~~~~~~~~
If the search or the routes can't be used, the rest of the package still works, but without the routes there is no name of
the current street either. Without its tiles, or if the manifest is damaged, the package isn't used at all. Other maps are
never affected. There is one message for each package in the log, and below the maps in the settings, for example "Wales,
search: the file has the wrong size".

* **The file is missing**, or **has the wrong size**: copy or load the package again.
* **This version of Navit is too old**: the package, or a part of it, was made for a later one.
* **The data is too old for this Navit**: the words in the file for the search were made with older rules than the ones of
  this Navit. Load a newer package.
* **Its description is damaged**: the manifest can't be read. The name of the field is in the message.

When Navit starts it only looks at the size and the beginning of each file. It doesn't compare the hashes in the manifest,
because that would take some seconds for each region. A package that you put into ``navit.json`` yourself also doesn't need
a signature.

The file for the search is only opened by the first search. If something in it can't be read then, or later, there is one
message in the log, and this package isn't searched any more until Navit starts again. It is still drawn and has routes.
If the disk is only too slow, like an old SD card that is busy with something else, Navit tries it again after 2 seconds.
That is so if the file can't be opened within 2 seconds, or after three searches one after the other that had to wait too
long for it. Each of these breaks is twice as long as the one before, up to 2 minutes. If everything goes well for ten
times as long, the next one is short again. A slow package can take at most half of the time of a search, the rest is for
the other ones. What you search for is never in the log.

Don't change the files of a package while Navit uses it. A new build belongs into a folder of its own.

.. _opening_hours:

Opening hours
~~~~~~~~~~~~~
The card of a place says in one line whether it is open, for example "Open until 18:00", "Closes in 20 min" or "Closed for the
season, opens 1 March". A tap on it shows all hours: the next seven days beginning with today, then the other seasons and
single days like Christmas, and the text of OpenStreetMap at the end. While driving there is only the line with the state.

* **"(may differ)"** means that the hours leave something out, mostly public holidays: Navit doesn't know when they are. It is
  also there on 25 and 26 December and on 1 January if the hours in the map don't say anything about these days. **On other
  holidays a place can be closed although Navit says "Open" without this hint**: many hours in OpenStreetMap don't mention
  holidays at all.
* The time is written like in the settings of your system (18:00 or 6:00 PM). It is always the one at the place. The table says
  so if your device is in another time zone.
* The plugs and the price of a car park or a charging station that is always open are before the state, which is only "Open" if
  there is no space for "Open 24 hours".
* If the vehicle arrives after the place has closed, or up to 30 minutes before that, the page with the routes says it instead
  of the arrival time: "Closed when you arrive (19:40)". That is only for the destination and not for stops.
* The lists of places and the results of the search have the state in their second line. In the lists for what is needed at
  once, like petrol stations or toilets, the places that are closed now come after the others (``open_first`` in
  ``search/common.json``). The order for a name that you have typed never depends on it.
* **"Open now"** above a list leaves out what is closed. Places whose hours aren't in the map stay, at the end and with "Hours
  unknown": they may be open, and in many regions most places are like this. If only a few places are open, Navit looks further
  away. The switch isn't there if the map has no hours for any place of the list. It is off again for the next list.
* **"restaurant open now"** typed in the search does the same: closed places are left out, and the list with all of them
  begins with the switch on. "24 hours" is only for the places that never close. If all are closed they are shown, with the
  time when they open. The words change nothing if the map has no hours.

* The list of the places along the route tells whether a place is open when you arrive there, and not now.

If the clock of the device is obviously wrong, or if the map only has the text, nothing of this is shown. The card has the text
of OpenStreetMap then, with words instead of its abbreviations if other places of the package have hours.

The format of the hours
~~~~~~~~~~~~~~~~~~~~~~~
``search.sqlite`` can have two details about them: ``opening_hours`` is the text of OpenStreetMap, and ``hours`` is what
the map compiler has made of it. Navit only calculates with ``hours``.

.. code-block:: none

  hours  = ( week | season ) *( "|" season ) [ "!" ]
  season = MMDD "-" MMDD ":" [ week ]
  week   = range *( "," range )
  range  = minute "-" minute

For example ``540-1020,1980-2460|1225-1226:!`` is Monday and Tuesday from 9:00 to 17:00, but closed on 25 and 26 December,
and may be different on some other days.

* The minutes count from Monday 0:00 in local time. The first one of a range is 0 to 10079, and the second one is later, by
  at most a week (10080). So Sunday 22:00 to Monday 2:00 is ``9960-10200``, and ``0-10080`` is always open.
* Ranges can have any order. If they touch or overlap they are one, also Sunday until 24:00 and Monday from 0:00.
* A season is from the first to the last of its days, in each year. If the first one is later in the year, the turn of the
  year is inside: ``1101-0229`` is November to February. 29 February is a day like the others, so a winter that ends on
  ``0228`` doesn't have it.
* **The last season that has a day counts**, and nothing of the ones before it. So the normal hours come first, then the
  seasons, and then single days. Only the first one can be without a date, it is for the whole year.
* A season without ranges is closed, and so is a day that isn't in any season. A place that is never open is ``0101-1231:``.
* A range up to 24 hours belongs to the day on which it begins. If the season ends on 31 October, a bar still closes at 2:00
  on 1 November. A longer range is cut at each midnight, so that a season can begin and end on any day of the week.
* ``!`` means that something was left out, like public holidays or "by appointment". The hours may differ then.
* There are only digits without zeros before them (but the dates always have four), and no spaces. At most 4000 letters, 50
  seasons and 400 ranges in each. If anything is wrong, all of it counts as unknown.

If ``hours`` is missing it isn't known whether the place is open. That is right for everything that can't be written like
this: sunrise and sunset, "the first Monday of the month", Easter, a certain year, or an unknown end like ``17:00+``.

The times are the ones of the first time zone in the manifest, also if you are in another one. If Navit doesn't know this
zone, or there is none, it isn't known whether a place is open: the zone of the device is never used instead. **On Linux the
time zones come from the package** ``tzdata`` **of the system** (``/usr/share/zoneinfo``), so it has to be installed, also on
a small board.

When the clocks go back, an hour comes twice. A bar that closes at 2:30 has closed when it is 2:30 for the first time. If the
clocks go forward and there is no 2:30, it closes when they are changed.

A board without a battery can start with a wrong clock. If the clock is before the date of ``build`` or more than 10 years
after it, it isn't known whether a place is open.

The code is in ``navit/core/opening_hours.h``, and the texts for the user are made in ``navit/core/opening_texts.h``.

Charging and fuel
~~~~~~~~~~~~~~~~~
The card of a charging station has its plugs with their number and power ("2 × CCS 150 kW, 2 × Type 2 22 kW") and whether it
costs something. After a tap there is also: for cars or not for cars (many are for bicycles), the price, contactless payment,
how long one can stay, the number of places and the network. A petrol station has its kinds of fuel. These are the details in
``search.sqlite``, with the keys of OpenStreetMap:

* ``socket:<name>`` and ``socket:<name>:output``, for example ``socket:type2_combo=2`` and ``socket:type2_combo:output=150 kW``.
  A power that this plug can't have is left out: many write the number of plugs or the power of the whole station there.
* ``motorcar``, ``fee``, ``charge``, ``payment:contactless``, ``maxstay``, ``capacity``, ``network`` and ``access``
* ``fuel:<name>=yes``. A fuel with ``no`` isn't shown.

What the map doesn't have is left out, Navit never guesses.

The manifest
~~~~~~~~~~~~
It is a JSON file in UTF-8 with at most 1 MB and 16 levels. Navit reads these fields of it, and ignores all others:

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``format``                     ``waypack``
``version``                    ``1.0``. Any 1.x is read, but no other major version.
``region``                     An id like ``gb-wls``, with small letters, digits and ``-``. All builds have the same one.
``name``                       Its name by language, like ``{"en": "Wales", "cy": "Cymru"}``. ``en`` has to be there.
``languages``                  The languages that names in the package have, like ``["en", "cy"]``. The search uses its
                               words for them. Can be left out.
``countries``                  Codes like ``["GB"]``, for the postcodes and because people write the country behind an
                               address. Can be left out.
``timezones``                  Names of time zones like ``["Europe/London"]``. The first one is used for the opening hours of
                               all places, see `Opening hours`_, and for streets that are closed at certain hours. Can be
                               left out.
``build``                      The date of the data and two more digits, like ``2026110101``
``min_navit``                  The oldest version of Navit that can use it, like ``0.6.0``
``edge``                       ``complete`` or ``cut``, see above
``area``                       Where the package has everything: a MultiPolygon of GeoJSON with at most 2000 points. The
                               last point of each line has to be the first one.
``attribution``                Who has made the data: a list with ``text``, ``url``, ``licence`` and ``licence_url``. At least
                               one entry with a ``text`` has to be there.
``parts``                      A list of at most 16 parts
============================== ===================================================================

Each part has these fields:

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``part``                       ``tiles``, ``search`` or ``routing``. Others are ignored.
``version``                    Like the one of the package. Another major version only disables this part.
``required``                   ``true`` if the package makes no sense without it
``installed``                  ``name`` and ``size`` (in bytes) of the file. The name has to be the one in the first table.
``normaliser``                 Search: the version of the rules for its words. It has to be the one of Navit, which is 1.
``variant``, ``profiles``      Routes: ``car`` or ``all``, and the vehicles that it has data for. The manifest can list both
                               variants, the size of the file tells which one is there.
``engine``                     Routes: ``valhalla``
``engine_version``             Routes: the version of Valhalla that made the data. The one of Navit has to have the same
                               major version.
``engine_min``                 Routes: the oldest version of Valhalla that can read the data
``dataset``, ``joins``         Routes: the number of the build, and whether other regions with the same number continue it
============================== ===================================================================

The code is in ``navit/core/region_package.h``.

To load and install a package, Navit also needs these fields:

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``installed`` of a part        Also ``sha256``, in hexadecimal with small letters
``download`` of a part         ``name``, ``size``, ``sha256`` and ``compression`` (``none`` or ``zstd``) of the file on the
                               server
``maker`` of the package       Who has made it, at most 100 letters. Can be left out. Nobody checks whether it is true.
============================== ===================================================================

Installing maps
~~~~~~~~~~~~~~~
Navit has a folder for the maps that it installs: ``$NAVIT_MAPS_DIR`` (``~/.navit/maps``), unless ``map_manager`` in
``navit.json`` has another one. **All packages in this folder are used without an entry in** ``mapsets``, also the ones that
you have copied there yourself:

.. code-block:: none

  maps/installed.json                  which build of each region is used, written by Navit
  maps/installed.json.last             the version before, in case that the other one is damaged
  maps/gb-wls/2026110101-car/          the build and the kind of its routes
  maps/gb-wls/2026120101-car.part/     is being installed
  maps/gb-wls/2026100101-car.old/      is being deleted

The kind is ``car``, ``all``, ``car-joined``, ``all-joined`` or ``none``. If there is a folder with this name already, the next
one ends with ``-r2``.

* **What Navit has made** is in ``installed.json``, before the folder exists. Only these folders are ever changed or
  deleted, and in them only the files of a package. What is behind a symbolic link or a junction isn't touched.
* **What you have put there** isn't in that file. Navit uses it, but doesn't change or delete it. If there are several builds
  of a region, a newer one of yours is used instead of the installed one, and an older one only if nothing else can be opened.
* If ``installed.json`` is lost, the maps aren't: the newest build of each region is used then. Navit can't tell any more
  which folders are its own, so it doesn't delete them.
* If the used build can't be opened any more, or somebody has deleted it, the one before is used if it is still there. The
  list of maps says so, and Navit can load the build again.
* A package that is switched off in ``mapsets`` (``"enabled": false``) isn't used, although it is in this folder.

**A map can be used at every moment**, also if the power fails while a new one is installed:

1. The new folder is written into ``installed.json`` as ``wanted``, then it is made with ``.part`` at its end.
2. The manifest is loaded and compared with its hash and signature. Files that are the same as in the build before aren't
   loaded again: they get a second name on the disk (a hard link), or are copied if the disk can't do that.
3. Navit checks the space: what has to be copied and loaded, the largest file while it is unpacked, and 100 MB in addition.
4. The other files are loaded one after the other, with ``.download`` at the end of their names. An interrupted download goes
   on where it was.
5. The largest one is unpacked first. Its hash is computed at the same time, everything is flushed to the disk, and the
   packed file is deleted.
6. All parts are opened like at the start of Navit, and the index for the search is checked completely.
7. The folder gets its name without ``.part``, and ``installed.json`` tells that it is the active one. **This is the moment when
   the new build counts.**
8. Navit uses the new build, see below. As soon as nobody needs the files of the old one any more, it is renamed to ``.old``
   and deleted. If Navit ends before that, it does this at the next start, after it has opened the new one.

**Navit doesn't need another start** to use what was installed or to forget what was removed:

* Everything that changes within a second is one change. While you drive on a route, Navit waits until the next maneuver is at
  least 300 m and 20 s away, and until no route is calculated. After 3 minutes it doesn't wait any longer.
* Only the maps that are new are opened, by a thread of its own. The picture stays until there is a new one.
* The route is calculated again, and you follow the last one until the new one is there. If there is none on the new maps, for
  example because you have removed the region, Navit says so and still guides you on the last one. Your destination and your
  stops stay. The files of the last map stay on the disk until you don't need that route any more.
* If a disk or a card with maps is taken out, Navit says once which maps are gone, and goes on with the others. It looks every
  10 seconds whether all files are still there, without reading them. When the maps are there again they are used again. That is
  the same for a card that is only put in after the start, if its folder is in the configuration.

Take out a card only while Navit doesn't run if you can. The system may refuse to eject it because its files are open. Navit
goes on in nearly all cases: the parts of ``routing.tar`` that can't be read any more count as empty, and all other files are
only read by functions that can fail. There is one exception. If the card is taken out in the few milliseconds in which Valhalla
puts a new route together, the program can crash.

What was interrupted goes on at the next start. Only one Navit can change the maps in a folder, another one still uses them.
If the folder was on a card that isn't there any more, nothing is written, and no new folder is made in its place. A single
file can have 4 GB on a disk with FAT32, larger ones are refused before anything but the manifest is loaded.

If the disk is full, what was loaded stays, so that the installation can go on when there is space again. Cancelling it
deletes that, and removing another map also gives space back. Navit writes ``installed.json`` before it deletes a map; if there
is no space even for that, it deletes ``installed.json.last`` first.

**The maps can be moved to another disk** on the page for maps, unless ``map_manager`` has another folder than
``$NAVIT_MAPS_DIR``. The folder on the other disk is ``navit-maps``. ``map_settings.json`` tells where the maps are, and it is
beside the file with the saved places, so inside of the device. The order is:

1. ``map_settings.json`` says that the maps are being moved, so that this goes on after a restart.
2. Navit looks at what is on the other disk already, because that can be from anybody. If there is a map that has no signature of
   Navit or of a maker who was accepted here, and that the user hasn't agreed to, nothing is done. What the list there still
   wants to install is cancelled, and it doesn't decide which makers are trusted.
3. A map there stays if it is the same or a newer build, has the search and the routes of the other one, and if all of its files
   have the right hash. Otherwise the other one is copied and replaces it. Navit checks the space for all copies together. The
   new folders are written into ``installed.json`` of the other disk as something to delete, so that nothing stays there for
   ever if this is given up.
4. All files are copied and flushed there, as for a new map. Then Navit reads each copy again, compares the files with their
   hashes, and opens the map. If a copy is damaged but the map in the last folder isn't, nothing is moved, and Navit says that
   the new card or disk may be broken. A map that was damaged before stays as damaged as it was, and **Check** finds it. Files
   without a hash in their manifest can't be checked.
   The copies have to be read from the disk itself, because the system would give back what it still has in its memory. Windows
   can do that. Linux and Android are asked to forget the file first, which they do unless another program uses it. On macOS and
   iOS it can still be the memory of the system. A card with a memory of its own can answer from that one everywhere.
5. ``installed.json`` of the other disk tells that all of them are active, in one step.
6. ``map_settings.json`` tells that the maps are there. **This is the moment when the other folder counts.**
7. The program opens the maps there. As soon as it has closed a map in the last folder, Navit deletes it. The maps can be moved
   again before that, ``map_settings.json`` has a list of all folders that are still to be emptied.

If something fails before step 6, everything new is deleted and the maps stay where they are. Packages without an entry in
``installed.json`` are copied too and belong to Navit then. The ones in the last folder stay, because you have put them there.
``map_settings.json`` also has the names of the installed maps and their folder, to show what is missing if the card isn't there.
With another folder in the configuration they aren't missing.

Packages of others
~~~~~~~~~~~~~~~~~~
The signature of a package is ``manifest.json.sig``: 64 bytes, Ed25519 (RFC 8032) over the exact bytes of the manifest. The
hashes in the manifest cover all other files. **Navit doesn't know any key yet, because no maps are published.** There is no
setting to add one.

Everybody can make packages. To sign them, make a key of your own and offer its public part, 32 bytes, as
``manifest.json.pub``:

* Navit asks once whether the user wants a package that isn't from Navit, before anything but the manifest is loaded.
  Afterwards the list of maps only has a small note. The answer counts for the new package only, until that is installed.
* Updates with the same key don't ask again. Another key does, and also each package without a signature.
* If the signature doesn't fit to the package, it is refused without a question.
* The key proves that an update is from the same maker, and not who that is.

This is only about maps that Navit installs. A folder that you have copied yourself needs no signature.

A package in one file
~~~~~~~~~~~~~~~~~~~~~
For a USB stick a whole package can be a single file. Its name should be ``<region>-<build>.waypack``, like
``gb-wls-2026110101.waypack``. Navit only needs the ending.

It is a plain tar (``ustar``) that isn't packed as a whole, with the same files that a server would have:

.. code-block:: none

  manifest.json              at the beginning, so that Navit finds it quickly
  manifest.json.sig          64 bytes, can be left out
  manifest.json.pub          32 bytes, only for a maker that Navit doesn't know
  tiles.pmtiles
  search.sqlite.zst
  routing-car.tar.zst        or another kind, one is enough

This makes such a file out of what is on the server:

.. code-block:: sh

  tar --format=ustar -cf gb-wls-2026110101.waypack manifest.json manifest.json.sig manifest.json.pub \
      tiles.pmtiles search.sqlite.zst routing-car.tar.zst

* **The names have no folder in front of them**, also not ``./``. Everything else in the file is skipped, and nothing is
  ever written to a name that comes from it.
* Each name is there once, and there are at most 100 entries. The size of an entry is a usual octal number, so it has less than
  8 GB.
* The two empty blocks of a tar are at the end. Without them Navit takes it for a copy that was interrupted.
* The bytes have to be the ones that the manifest describes. A kind of routes that the manifest has but the file hasn't
  isn't offered.
* It needs less than 4 GB for a stick with FAT32. As a file of a release on GitHub it can have up to 2 GB.

Navit looks for these files at the top of each drive and in its folder ``maps``. Then the steps in `Installing maps`_ are the
same, only that the files are copied and not downloaded: the space, the signature, the hashes, the question about the maker. If
the stick is taken out, what was copied stays, and it goes on when the stick is back. To try this without a stick, set the
variable ``NAVIT_DRIVES`` to one or several folders, separated like the ones in ``PATH``. Navit takes these for its drives then.

The list of maps
~~~~~~~~~~~~~~~~
**If you make maps**, tell your users the address of your list. They write it into their ``navit.json``, there is no setting
for it in the program:

.. code-block:: json

  "map_manager": {"catalog": "https://maps.example.org/catalog.json", "folder": "$NAVIT_MAPS_DIR"}

It has to begin with ``https``. A server that only offers files is enough, see below for the three that it needs beside each
other. Publish your public key somewhere else too: the question about the maker shows it under **Details** in groups of four
digits, so your users can compare them.

Navit finds the maps that it can install in a JSON file, the catalog. It is
in UTF-8 and has at most 2 MB, 8 levels and 5000 regions:

.. code-block:: json

  {
      "format": "waypack-catalog",
      "version": "1.0",
      "number": 12,
      "created": "2026-11-02T08:00:00Z",
      "maker": "Example Maps",
      "regions": [
          {"region": "gb", "name": {"en": "Great Britain", "de": "Großbritannien"}},
          {
              "region": "gb-wls",
              "parent": "gb",
              "name": {"en": "Wales", "cy": "Cymru"},
              "build": 2026110101,
              "bounds": [-5.7, 51.3, -2.6, 53.5],
              "min_navit": "0.6.0",
              "manifest": {
                  "url": "gb-wls-2026110101/manifest.json",
                  "size": 45565,
                  "sha256": "64 digits",
                  "signature": "128 digits",
                  "key": "64 digits"
              },
              "kinds": [{"kind": "car", "download": 160834000, "installed": 246278000}]
          }
      ]
  }

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``format``, ``version``        Like the ones of the manifest: another major version isn't read, a minor one only adds
                               something
``number``                     **Higher in each new catalog.** One with a lower number than the last one is refused, so that
                               nobody can hide an update with an old list. It isn't a time, so a wrong clock doesn't matter.
``created``, ``maker``         Only to show them, can be left out
``region``                     The id in the manifest, or the one of a group
``name``                       By language, ``en`` has to be there
``parent``                     The group that it is in. A group can be in another one. Can be left out.
``build``                      The one in the manifest. **A group has neither this nor any field below it.**
``bounds``                     West, south, east and north in degrees. West is higher than east at the date line.
``min_navit``                  Like in the manifest, can be left out
``manifest``                   ``url``, ``size`` in bytes and ``sha256`` of the manifest. ``signature`` is the content of
                               ``manifest.json.sig`` in hexadecimal, without it the user is asked. ``key`` is only for makers
                               that Navit doesn't know.
``kinds``                      What the user can choose from. The sizes are in bytes for all files together and are only shown,
                               the manifest has the ones that count.
============================== ===================================================================

* The address of the manifest can be relative to the one of the catalog. Only ``https`` is used. The other files are beside
  the manifest, with these names: ``tiles.pmtiles``, ``search.sqlite.zst`` and ``routing-car.tar.zst``, or ``routing-`` with
  another kind. This also works with the files of a release on GitHub, which can have up to 2 GB each.
* **The catalog has a signature too**: ``catalog.json.sig`` beside it, and ``catalog.json.pub`` for a key that Navit doesn't
  know. One without a signature is refused. If the user accepts the key of a catalog, its packages with the same key don't
  ask again.
* A region with a mistake is left out, the others can still be installed.
* The last good list is kept, for the time without a network.
* Compress the files with ``zstd -19 --long=27``. A window of more than 128 MB is refused, and so is a file with several frames
  or with anything behind the first one.

The code is in ``navit/core/map_catalog.h``, ``navit/core/map_file.h``, ``navit/core/map_store.h`` and
``navit/core/map_manager.h``.
