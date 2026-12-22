Display Options
===============

* **renderer**: how the map is drawn. ``"cpu"`` works on all devices. ``"gpu"`` uses the graphics card, and shows buildings with their height if the map is tilted. It needs a graphics card with a driver for Direct3D 11, OpenGL, OpenGL ES or Vulkan. A version of Navit that was built without it uses ``"cpu"`` instead. ``"quick3d"`` shows the same map as ``"gpu"``, but with Qt Quick 3D. It is only there to compare them and will be removed. A version of Navit without it uses ``"gpu"`` instead. The environment variable ``NAVIT_RENDERER`` has precedence.
* **screen_insets**: the pixels at the left, top, right and bottom of the screen that can't be used for buttons and texts, because they are behind a frame or a rounded corner. An example is ``"screen_insets": "0,24,0,0"``. The map is drawn there nevertheless. Areas that are reported by the operating system are always left out.

The sizes of the user interface depend on the screen. The environment variable ``QT_SCALE_FACTOR=1.5`` makes everything larger.
