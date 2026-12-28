While the vehicle drives, a small sign with the distance is at the left edge of the map before a level crossing, a sharp bend that it approaches too fast, a school or a speed camera. The place has a mark on the map meanwhile. There is one sign at a time, the one of the place that comes first, and each place is told once per drive. A school has only a sign if there is nothing else to tell. It is the same with and without a route.

.. code-block:: json

  "alerts": {
    "level_crossings": true,
    "sharp_bends": true,
    "schools": true,
    "speed_cameras": false,
    "voice": true
  }

* **level_crossings**: places where a street crosses a railway that is in use. Trams and disused lines don't count. A light rail counts as a tram if its track is in a street near the crossing, or if there are traffic signals. Several crossings within 150 m are told once. The default is ``true``.
* **sharp_bends**: only bends for which the vehicle is clearly too fast, and only the first one of a winding road, unless a later one is much tighter. The default is ``true``.
* **schools**: from Monday to Friday, from 7 to 17 o'clock, unless the map knows the hours of the zone. There is only the sign, the voice says nothing. It needs a map package, because the older maps don't know the time zone. The default is ``true``.
* **speed_cameras**: fixed cameras that are on the map. The default is ``false``, and it does nothing in many countries, see below. It needs a map package: the older maps don't tell in which country a street is, so there never are any with them.
* **voice**: ``false`` for the signs without the voice. The default is ``true``.

These are the values for the first start. The driver changes them in the menu with *Settings*, *Alerts*, and Navit remembers that.

A sign comes about 12 seconds before the place, at least 100 m, and 8 seconds before a school. It isn't there below 7 km/h, or as long as it isn't sure on which street the vehicle is. The voice never interrupts anything for it: an alert waits until an announcement for a turn is over, also if that one only comes within the next seconds, and is left out if there is no time for it any more. The sentences exist in English, German, French and Hungarian. In languages without them there is only the sign. All of this depends on what is on the map: a place that is missing there can't be told.

Speed cameras and the law
=========================
**This isn't legal advice.** Some countries forbid drivers to be warned of cameras, and the rules change. The driver is responsible for knowing the ones of the country where he drives.

Navit looks at the country in which the vehicle is, not at the one of the destination or of the language. Cameras are only told where the table says "allowed", whatever the setting is. "Not known" is treated like "forbidden", and so is a country that isn't in the table or a position whose country isn't known. The page with the settings says why there are none.

==================== ======================= ==============================================================
Country              Rule                    Source
==================== ======================= ==============================================================
Austria              allowed                 ADAC [1]_
Belgium              allowed                 ADAC [1]_
Czechia              allowed                 ADAC [1]_
Denmark              allowed                 only devices that receive or jam signals are forbidden [2]_
Finland              allowed                 ADAC [1]_
Hungary              allowed                 only jammers are forbidden, ADAC [1]_
Ireland              allowed                 the police publishes the places for navigation systems [3]_
Luxembourg           allowed                 ADAC [1]_
Netherlands          allowed                 ADAC [1]_
Portugal             allowed                 ADAC [1]_
Romania              allowed                 only jammers are forbidden, ADAC [1]_
Serbia               allowed                 ADAC [1]_
Spain                allowed                 ADAC [1]_
Sweden               allowed                 only devices that receive signals are forbidden [4]_
United Kingdom       allowed                 RAC [5]_
United States        allowed                 only radar detectors are forbidden, in some states [6]_
France               only as a danger zone   Code de la route, R413-15 [7]_
Cyprus               forbidden               TomTom [8]_
Germany              forbidden               StVO § 23 (1c) [9]_
Kuwait               forbidden               TomTom [8]_
Liechtenstein        forbidden               TomTom [8]_
North Macedonia      forbidden               TomTom [8]_
Switzerland          forbidden               SVG Art. 98a [10]_
Turkey               forbidden               Sygic [11]_
Italy                not known               only allowed with conditions, which weren't checked
Norway               not known               a ban was proposed
Poland               not known               the sources don't say whether a list of places is allowed
all others           not known               no rule was found, or the sources contradict each other
==================== ======================= ==============================================================

**This is only about the alerts.** The layouts for the map can also draw the cameras as small icons (``tec_common``), like they always did. They do that in every country and whatever the setting is. In a country where a navigation system mustn't show cameras at all, take ``tec_common`` out of the layout.

In France, only zones without the exact place may be shown. Navit has no such zones, so there is nothing.

All sources were read on 28 December 2026:

.. [1] `ADAC, radar detectors and apps in Europe <https://www.adac.de/verkehr/recht/verkehrsvorschriften-deutschland/radarwarner/>`_, table of May 2025
.. [2] Bekendtgørelse 748/1998, after `speedcams.world <https://speedcams.world>`_, 30 October 2026
.. [3] An Garda Síochána, announcement of the new zones for mobile cameras, December 2025, `garda.ie <https://www.garda.ie>`_
.. [4] `Lag 1988:15 <https://data.riksdagen.se/dokument/sfs-1988-15.html>`_
.. [5] `RAC, speed cameras <https://www.rac.co.uk/drive/advice/cameras/speed-cameras/>`_, 27 November 2026
.. [6] For example Code of Virginia, § 46.2-1079, and `speedcams.world <https://speedcams.world>`_, 30 October 2026
.. [7] `Code de la route, R413-15 <https://www.legifrance.gouv.fr/codes/article_lc/LEGIARTI000025111528>`_
.. [8] `TomTom, countries where the service isn't permitted <https://help.tomtom.com/hc/en-gb/articles/360013899980>`_, 2026
.. [9] `StVO § 23 <https://www.gesetze-im-internet.de/stvo_2013/__23.html>`_
.. [10] `SVG Art. 98a <https://www.fedlex.admin.ch/eli/cc/1959/679_705_685/de>`_
.. [11] `Sygic, speed cameras <https://www.sygic.com/speed-cameras>`_, 2026, and law 2918, Art. 51

The same table is in ``navit/core/camera_rules.cpp``. Who changes one of them has to change both.
