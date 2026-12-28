Natural voices
==============
A natural voice sounds like a person. It is a file of 20 to 120 MB that a program of its own turns into speech, see
:doc:`development/speech_engine`. Navit comes with neither of them. As long as one of the two is missing, the voice of the
system speaks. This page is about the voices: how to choose one, their packages, and the list that Navit can download them from.

**A voice is data.** Navit never starts anything from a package or a list, and never downloads a program.

How to choose a voice
---------------------
The page is in the menu at **Settings**, **Voice**, while the car is parked. It shows the language, the size and the licence of each
voice before anything is downloaded. Tap on its name for more, and to listen to it: every voice says the same sentence.

* **Download** loads a voice, and **Use** lets it speak from then on, also after a restart. The sentence that is just spoken ends
  before. An interrupted download goes on where it was. If **Download only with Wi-Fi** is on at the page for maps, voices wait
  for Wi-Fi as well.
* There is one choice for each language. If Navit gets another language, the voice for that one speaks, or the one of the system.
* **Import** copies a voice from a USB stick, a card or the folder for downloads. It is found at the top there, in
  a folder, or in a folder in ``voices``. That can be a package as described here, or the files ``.onnx`` and ``.onnx.json`` of a voice for Piper, best with
  their ``MODEL_CARD``. This needs no list and no internet.
* If the program for the voices is missing, or if it fails, the page says so and the voice of the system speaks.
* If a voice doesn't work that you have just chosen or updated, the natural voice before it goes on, also after a restart. The
  page says which one speaks. When you delete the new one, you have the last one again.
* The licence of an imported voice for Piper is the one in ``MODEL_CARD``. All of these files have the same name, so Navit only
  uses one that is clearly about this voice: its heading has the name and the quality of the voice, like "Model card for anna
  (high)", or there is no heading like that and no other voice in the folder. Otherwise the page says that the licence isn't known. So keep
  each voice in a folder of its own.

**The program has to be installed once.** Navit takes the first one of these:

1. ``program`` in ``speech.voices.engine`` of ``navit.json``, see :doc:`configuration/advanced`
2. in the folder ``voice-engine`` beside the one of the voices, usually ``.navit/voice-engine`` in your home folder:
   ``navit-voice-engine`` (``navit-voice-engine.exe`` on Windows), or an environment of Python with ``piper_engine.py`` in it
3. a program ``navit-voice-engine`` in one of the folders of ``PATH``

This makes such an environment with Piper on Linux. It is a separate program with a licence of its own, the GNU General Public
License 3.0:

.. code-block:: sh

  python3 -m venv ~/.navit/voice-engine
  ~/.navit/voice-engine/bin/pip install piper-tts
  cp contrib/speech/piper_engine.py ~/.navit/voice-engine/

And on Windows, in PowerShell:

.. code-block:: powershell

  py -m venv $HOME\.navit\voice-engine
  & $HOME\.navit\voice-engine\Scripts\pip install piper-tts
  copy contrib\speech\piper_engine.py $HOME\.navit\voice-engine

Then tap on **Look again** on the page.

The package of a voice
----------------------
A folder with these files, and no other ones:

============================== ===================================================================
File                           Content
============================== ===================================================================
``manifest.json``              What the voice is, and which files belong to it
``voice.onnx``                 The model, as for `Piper <https://github.com/OHF-Voice/piper1-gpl>`_
``voice.onnx.json``            Its settings
``LICENSE``                    Under which licence it is, with its text or its address
``MODEL_CARD``                 What the maker of the model says about it. A list only has voices with both of these.
``sample.wav``                 A short sentence to choose the voice, can be left out
============================== ===================================================================

.. code-block:: json

  {
      "format": "navit-voice",
      "version": "1.0",
      "voice": "en_GB-anna-high",
      "build": 1,
      "name": "Anna",
      "language": "en_GB",
      "quality": "high",
      "author": "Example Voices",
      "source": "https://voices.example.org/anna",
      "licence": {"name": "Public domain"},
      "files": [
          {"name": "voice.onnx", "size": 114199011, "sha256": "64 digits"},
          {"name": "voice.onnx.json", "size": 4964, "sha256": "64 digits"},
          {"name": "LICENSE", "size": 178, "sha256": "64 digits"},
          {"name": "MODEL_CARD", "size": 575, "sha256": "64 digits"},
          {"name": "sample.wav", "size": 170028, "sha256": "64 digits"}
      ]
  }

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``format``, ``version``        Another major version isn't read, a minor one only adds something
``voice``                      The id. It begins with the language, then there are one to three words with a ``-`` before each.
                               They only have small letters, digits and ``_``. 60 letters at most.
``build``                      A whole number. A higher one is an update of the same voice.
``name``                       For the driver, at most 60 letters
``language``                   Like ``en_GB``. Only the part before the ``_`` decides whether the voice can say the prompts.
``quality``                    ``x_low``, ``low``, ``medium`` or ``high``. Can be left out.
``author``, ``source``         Who has made it, and the address of a page about it
``licence``                    ``name``, and the address of its text in ``url`` if there is one
``speaker``                    One of the names in ``speaker_id_map`` of the settings, for a model with several ones
``min_navit``                  Voices for later versions can't be installed. Can be left out.
``files``                      Size in bytes and SHA-256 of all other files
============================== ===================================================================

Everything is checked before the voice is used, because it can be from anybody: the names, sizes and hashes of the files, that
the numbers in the settings are possible ones, that the voice speaks the language that it says, and that no text is a path
or an option for a program. A package that doesn't say its author, source or licence can still be used from a stick or folder,
Navit says so then. The model itself is read by the program that speaks, which should check it as well.

Where the voices are
--------------------
Navit keeps them in ``.navit/voices`` in your home folder, or where the variable ``NAVIT_VOICES_DIR`` says. Each build has a
folder ``<voice>/<build>``. While it is loaded this is ``<build>.part``, and it gets its name when all files are there and right.
So a voice is always complete, also after a power loss. If there are several builds, the highest one is used and the others are
deleted as soon as nobody needs them. The last build that has worked stays until the program was ready with the new one. You can
also copy a package there yourself. An imported voice for Piper gets an id like ``en_GB-anna-high-own``.

Navit only deletes files with the names from above, and never something behind a link.

Which voice speaks is in ``voice_settings.json``, beside the saved places. There is one choice for each language, and the last
voice that was ready to speak.

How to make packages
--------------------
``contrib/speech/voice_package.py`` makes packages out of the voices for Piper, and the list of them. It only needs Python 3.9:

.. code-block:: sh

  python voice_package.py package --author "Example Voices" --sample hello.wav en_GB-anna-high.onnx public
  python voice_package.py list --maker "Example Voices" public
  openssl genpkey -algorithm ed25519 -out key.pem
  python voice_package.py sign --key key.pem public/voices.json

* **The licence is the one in the file MODEL_CARD, and it is never guessed.** The tool takes public domain, CC0, CC BY, CC BY-SA,
  MIT, Apache 2.0 and BSD. It refuses a voice if the card says nothing, only "See URL" or something else that isn't clear, and
  also if the voice isn't for everybody and every purpose, like the ones for non-commercial use only. The author is often not in
  the card, so you have to say who that is.
* It also refuses a voice whose ``MODEL_CARD`` is about another one, and one with settings that Navit wouldn't use.
* The sample should be this sentence, so that voices can be compared: "In 300 meters, turn left onto Station Road". In German
  it is "In 300 Metern links auf Bahnhofstraße abbiegen", in French "Dans 300 mètres, tournez à gauche sur Rue de la Gare", and in
  Hungarian "300 méter múlva forduljon balra, erre: Állomás utca".
* Put the folder ``public`` on a server that has ``https``. Keep the key secret and don't lose it: with another one Navit asks
  your users again whether they trust you.

The list of voices
------------------
No list comes with Navit. The page for voices can only offer to import one until ``speech.voices.catalog`` in ``navit.json`` has the
address of a list:

.. code-block:: json

  "speech": {"enabled": true, "type": "qt", "voices": {"catalog": "https://voices.example.org/voices.json"}}

The list is a JSON file in UTF-8 with at most 1 MB and 2000 voices:

.. code-block:: json

  {
      "format": "navit-voices",
      "version": "1.0",
      "number": 3,
      "created": "2026-12-01T10:00:00Z",
      "maker": "Example Voices",
      "voices": [
          {
              "voice": "en_GB-anna-high",
              "build": 1,
              "name": "Anna",
              "language": "en_GB",
              "quality": "high",
              "author": "Example Voices",
              "source": "https://voices.example.org/anna",
              "licence": {"name": "Public domain"},
              "download": 114374756,
              "manifest": {"url": "en_GB-anna-high-1/manifest.json", "size": 1204, "sha256": "64 digits"},
              "sample": {"url": "en_GB-anna-high-1/sample.wav", "size": 170028, "sha256": "64 digits"}
          }
      ]
  }

* A voice has the same fields as in its manifest, and the two have to agree. ``author``, ``source`` and ``licence`` can't be left
  out here. ``download`` is the size of all files together, the driver sees it before he downloads the voice.
* An address can be relative to the one of the list. The other files are beside the manifest.
* ``number`` is higher in each new list, one with a lower number than the last one is refused.
* **The list has a signature**, ``voices.json.sig``, and ``voices.json.pub`` with the key. The rules are the ones of
  :doc:`the list of maps <maps>`: one without a signature is refused, and if the key isn't one that Navit knows, it asks once
  whether the user trusts the maker. Navit doesn't know any key yet. The hashes in the list and in the manifests cover
  everything else.
* A voice with a mistake is left out, the others can still be installed.

The code is in ``navit/core/voice_package.h``, ``navit/core/voice_catalog.h`` and ``navit/core/voice_manager.h``.
