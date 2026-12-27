Getting a map
-------------
Open the menu and tap **Maps**. The page has three parts:

* **On this device**: the maps that you have, how large each one is and which day it shows. A tap on a map shows more about
  it and the button to delete it. **Update** downloads a newer one, and with several there is a button for all of them. Your last
  map is used until the new one is ready.
* **Suggestions**: maps for the place where you are and for your destination, if you have none there. Navit only knows
  roughly where the borders are, so there can be two for the same place.
* **All maps**: what the server offers, in groups like countries. **Show maps** downloads this list, and **Refresh** looks whether
  there are newer maps. Navit only does this by itself if you want that, see `Updates`_. The button with the magnifying glass
  finds a region by its name, in all languages that the list has and also without accents.

**Download** gets a map. You can use Navit in the meantime: the entry in the menu tells how far it is and when it is ready,
and what was interrupted goes on at the next start of Navit. **Pause** keeps what is there already, so that **Continue** only
downloads the rest. A tap on the map shows the button to **cancel** it: that deletes what was downloaded so far, and Navit asks
before if it is more than a few megabytes. If a map doesn't fit on the device, its row says how much space is missing.

Without the internet a map can come from a USB stick, see `Maps from a USB stick`_.

This page can't be used while you drive, but a download goes on. If the page says that **no server for maps is
set**, your Navit doesn't have an address to download maps from. Navit has no server of its own yet. If the entry isn't in the
menu, this Navit was built without downloads or has no folder for maps.

To hide a map without deleting it, use **Settings**, **Maps in use**.

Updates
~~~~~~~
**Look for updates every day** lets Navit ask the server for its list once a day. It is off until you switch it on, and after
the first download Navit asks you once whether you want it. Only the small list is loaded, never a map: you decide about each
update. If there is one, a dot at the button for the menu shows it until you have looked at the page. There is no message, and
nothing at all while you drive.

If the clock of your device is wrong, Navit waits until it is right or until the program has run for a day.

**Download only with Wi-Fi** keeps Navit from loading maps with mobile data, or in a Wi-Fi with a limit like the one of a phone.
It is on from the beginning. A download waits then, its row says so, and **Download anyway** loads this one map now. If the
Wi-Fi is gone in the middle, it goes on later where it was. The switch is only there if your system tells Navit what kind of
network it uses, which Android and most Linux systems with NetworkManager do. Without it nothing waits.

Maps from a USB stick
~~~~~~~~~~~~~~~~~~~~~
A map can be a single file that ends with ``.waypack``, for a device without the internet or for a slow network:

1. Get the file on a computer, and copy it onto a USB stick or an SD card: at the top, or into a folder ``maps`` there. Navit
   doesn't look anywhere else, and the name of the file doesn't matter. Eject the stick properly, otherwise the file can be
   incomplete.
2. Plug the stick in and open the page **Maps**. Everything that Navit has found is below **On a USB stick or a card**, with
   its size and its date. If you plug it in while the page is open, that takes up to 10 seconds, or tap **Search again**.
3. **Install** copies the map to your device. The stick can be taken out as soon as the map is no longer being copied. The
   file stays on the stick, so you can use it for the next device.

It is checked like a map from a server, with `the question about the maker`_. If you take out the stick too early, your last map
stays. Put it back in and tap **Try again**, then Navit goes on where it was.

A file that is damaged or incomplete isn't installed. Copy it onto the stick again, that is nearly always the reason.

Navit looks at USB sticks, cards and other disks, but not at the one with the system. On Linux they have to be mounted, below
``/media``, ``/run/media`` or ``/mnt``. Android usually doesn't let programs read files that somebody has copied onto a card.

Deleting a map
~~~~~~~~~~~~~~
Tap on the map, then on **Delete**. Navit asks first. Afterwards there is no map of this region any more, and no search and no
routes in it. A route that you are following stays until you don't need it any more. Maps that you have copied yourself aren't
deleted here.

**Check** below your maps reads all files and tells whether one of them is damaged. That can take some minutes. **Repair**
downloads what is damaged again. A map that can't be opened at all any more can be downloaded again too.

The question about the maker
~~~~~~~~~~~~~~~~~~~~~~~~~~~~
Everybody can make maps for Navit. If some aren't from Navit itself, it asks once whether you trust their maker. The name in
the question is only what the maker says about himself, nobody has checked it. Say yes if you know where the address of the
server is from. All later maps of this maker are accepted then without another question.

**If Navit asks again and says that the maps are from somebody else now**, the server has maps with another key. That can be
harmless, for example if the maker has lost his old one. It can also mean that somebody has taken over the server. Ask the
maker before you accept it. Until then you keep the maps that you have.

**Details** shows the key of the maker, a long number. If the maker has published it on a website or in a manual, you can
compare them.

