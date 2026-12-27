Getting a map
-------------
Open the menu and tap **Maps**. The page has three parts:

* **On this device**: the maps that you have, how large each one is and which day it shows. They can also be on a memory card,
  see `Where the maps are`_. A tap on a map shows more about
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

Where the maps are
~~~~~~~~~~~~~~~~~~
Maps are large, and the memory of the device can be too little for them. Below your maps the page tells **where the maps are**. A
tap on that shows the other places with their free space: USB sticks, memory cards and other disks with at least 1 GB that
Navit can write to. They get a folder ``navit-maps``. If none is shown, put one in and wait up to 10 seconds. On Linux it has to
be mounted, below ``/media``, ``/run/media`` or ``/mnt``. Android doesn't let Navit do this.

**Move** copies all maps to the other place and then deletes them at the last one. The page shows how far it is:

* You can drive and use the maps all the time. Only installing and deleting has to wait.
* **Cancel** stops it, the maps stay where they are then. The same happens if the card is pulled out or is full.
* If one of your maps can't be opened any more, nothing is moved. Repair or delete it first, the page tells which one it is.
* If the power goes off or Navit is closed, it goes on with the next start. If the card isn't in then, it is given up and the maps
  stay where they are.
* The maps are only deleted when all of them are at the other place and Navit has opened them there. If you are following a
  route, that can take until its end.

Maps that you have copied into the folder yourself are copied too, but not deleted.

**The other place can have maps already**, for example from an earlier time. Navit names them before it moves anything. If you
have the same region, the newer map is used, but only if it has everything that the other one has and if none of its files is
damaged. If there are maps that aren't from Navit or from a maker whose maps you have, somebody else may have prepared the card:
Navit says so, and uses nothing of it if you don't agree. What was still being downloaded to that card is cancelled.

**If the card isn't there**, Navit goes on without its maps, also while you drive, and tells you once. The page still shows them,
as missing. Nothing is deleted or downloaded again. Put the card back in, and they are used again after a few seconds. If you have
lost it, tap on **Where the maps are** and choose another place: Navit begins there without maps. When the card turns up later,
move the maps to it. It keeps what it has, and of two maps of the same region the newer one.

**If the card is there but empty**, it may be another one, or somebody has formatted it. Put the right card in, or tap on **Begin
again** at the top of the page: Navit forgets the maps that were there and saves new ones on this card.

A card can have another letter on Windows after some time, for example if other disks are plugged in. Navit doesn't find it then.
Plug it in alone, or give it the old letter in the settings of Windows.

If the configuration names a folder for maps, that is the one, and there is no choice on this page.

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

