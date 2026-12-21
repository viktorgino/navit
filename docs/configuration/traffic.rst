Traffic information is optional. It is only available if Navit is built with the CMake option ``NAVIT_ENABLE_TRAFFIC``:

.. code-block:: bash

    cmake -DNAVIT_ENABLE_TRAFFIC=ON ..

The information comes from plugins, which are listed in ``navit.json``. ``type`` selects the plugin, and ``data`` tells it where to get the information from. A source with ``"enabled": false`` isn't used.

.. code-block:: json

    {
        "plugins": [
            { "path": "traffic_mock" }
        ],
        "traffic": [
            { "type": "mock", "data": "traffic.json" }
        ]
    }

The route is calculated again whenever the traffic changes, and when an event expires.

mock
~~~~
This is the only plugin so far. It reports the events of a file, to try out how Navit reacts to them. There is no plugin for live traffic information (such as TraFF or TMC) yet.

.. code-block:: json

    {
        "events": [
            {
                "id": "jam",
                "line": ["48.1000,11.5000", "48.1000,11.5100"],
                "direction": "forward",
                "delay": 900,
                "start_after": 30,
                "expires_in": 600,
                "description": "Traffic jam"
            }
        ]
    }

``id``
    Required. An event replaces an earlier one with the same id.
``line``
    Required. The latitude and longitude of points along the affected road. The line may be up to 25 m away from the road on the map, so it needs a point at every bend. A single point affects the closest road within 50 m, in both directions.
``direction``
    Which traffic is affected: ``forward`` (in the direction of the line, this is the default), ``backward`` or ``both``.
``delay``
    Additional time for the whole line in seconds.
``maxspeed``
    How fast the traffic is in km/h.
``closed``
    ``true`` if the road can't be used.
``severity``
    Only used if there is no delay and no speed, and the road isn't closed: ``moderate`` is half of the usual speed, ``major`` is up to 20 km/h and ``severe`` is up to 5 km/h. ``unknown`` and ``minor`` don't change the route.
``start_after``
    Seconds until the event is reported.
``expires_in``
    Seconds until the event is removed after it was reported. It stays if this is missing.
