Display Options
===============

* **renderer**: how the map is drawn. ``"cpu"`` works on all devices, ``"quick3d"`` uses the graphics card and needs a version of Navit with Qt Quick 3D. ``"gpu"`` also uses the graphics card and is going to replace ``"quick3d"``. It isn't finished: the route and the vehicle are still missing. If Navit was built without the one that is chosen, it uses ``"cpu"``. The environment variable ``NAVIT_RENDERER`` has precedence.
* **screen_insets**: the pixels at the left, top, right and bottom of the screen that can't be used for buttons and texts, because they are behind a frame or a rounded corner. An example is ``"screen_insets": "0,24,0,0"``. The map is drawn there nevertheless. Areas that are reported by the operating system are always left out.

The sizes of the user interface depend on the screen. The environment variable ``QT_SCALE_FACTOR=1.5`` makes everything larger.
