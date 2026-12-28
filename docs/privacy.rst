###############
Privacy pollicy
###############

Navit is a app which works fully offline and does not send any user data.

Maps are only loaded from the internet if ``map_manager`` in ``navit.json`` has the address of a list of maps. It is empty by default, and then no map can be chosen and nothing is loaded. With an address, Navit loads this list when you tap on the button for it on the page for maps. It only does that by itself if you switch on **Look for updates every day** there, then once a day and never with a map. It also loads the signature of the list, and the files of the maps that you install or update. An installation that was interrupted goes on at the next start, until it is done or you cancel it. These requests don't say who or where you are or which device you have, and there are no cookies. As with every download, the server sees the address of your internet connection and which files you load, so it can guess the region that you want to have.

The same is true for the voices: without the address of a list in ``speech.voices`` of ``navit.json`` nothing is loaded. With one, Navit loads the list, a voice or its sample only when you tap on the button for it. The texts that are spoken never leave your device.

Location data will only be used locally. If background usage is permitted the data is only used while the app is running which is indicated by a notification.

A short link to a place, like ``maps.app.goo.gl/...``, doesn't say where the place is, only the website that made it knows. Navit asks you before it looks it up there, each time. It only does this at the websites of Google, Apple, HERE and Bing (``google.com``, ``goo.gl``, ``maps.apple.com``, ``maps.apple``, ``here.com``, ``her.is``, ``bing.com`` and ``binged.it``), and only at the ones of the company that made the link. It uses an encrypted connection, and it only reads to which address the link leads and never a page. The request doesn't say who you are, but the website sees the address of your internet connection and which link it is. Links that contain the place are never looked up.

The card of a place can show a phone number and a website from the map. Navit never loads anything from the website. If you open one of them, another program of your device does this, for example the browser. Navit shows the whole address of a website before.
