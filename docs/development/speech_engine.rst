Speech engines
==============
Navit can speak with a program that runs all the time and turns text into sound, see ``process`` in :doc:`../configuration/advanced`. The program only makes the sound. Navit decides what is said and when, and plays it.

The voices that the user can choose on the page **Voice** need such a program, too, :doc:`../voice_package` tells where Navit looks for it. Its last argument is the path of the model, ``voice.onnx``, and its settings are beside it in ``voice.onnx.json``. For a model with several speakers there is ``--speaker=<name>`` before. The files are from the internet or a stick. Navit checks the settings and the hashes, but the program reads the model itself, so it should have as few rights as possible.

The program is always a process of its own. It is never linked, so it can be written in any language and have any licence, and a crash doesn't stop Navit. It is started without a shell, and texts are never a part of a command line.

What a program has to do
------------------------
It gets one JSON object per line on its standard input, and answers on its standard output. Both are UTF-8. What it writes to the standard error is only for the log of Navit.

When it has loaded its voice and could speak at once, it writes one line:

.. code-block:: json

  {"speech": 1, "rate": 22050, "channels": 1, "language": "en_GB"}

* **speech**: the version of this protocol
* **rate**: samples per second, from 8000 to 48000
* **channels**: 1 or 2
* **language**: of the voice. If the prompts of Navit are in another language, the program is ended and another voice is used. Only the part before the ``_`` or ``-`` is compared.

Navit asks for one sentence after the other:

.. code-block:: json

  {"say": 7, "text": "Turn left onto Station Road", "speed": 1.0, "urgent": true}

* **speed**: 2 if it should be spoken twice as fast
* **urgent**: the driver waits for it, so the first part should be there as soon as possible. It is missing if the sentence is only prepared. A program doesn't have to look at it.

The program answers with the number of the request and the sound. That can be all of it, or one part after the other, so that Navit can begin with the first one:

.. code-block:: none

  {"audio": 7, "bytes": 44100}
  <44100 bytes>
  {"audio": 7, "bytes": 21000}
  <21000 bytes>
  {"end": 7}

The bytes follow directly after the line feed, and the next line directly after them. They are samples with 16 bits and a sign, the lower byte is the first. With two channels, the one for the left ear is the first.

* ``{"end": 7, "error": "..."}`` says that this text can't be spoken. The program goes on with the next one.
* ``{"stop": 7}`` from Navit means that nobody needs the sentence any more. The program should end it as early as it can, because a more important one often follows at once. It still has to send the ``end``. It can also come too late, or for a sentence that the program hasn't begun with yet.
* The requests are answered in their order. Navit sends the next one before it has got an answer only after a ``stop``.
* The program has to end when its standard input is closed. It is killed when Navit ends, and Windows and Linux also do that if Navit crashes.

Navit kills the program and starts it again if it isn't ready after 60 seconds, if it doesn't write anything for 10 seconds although it has something to do, or if it sends something else than what is described here. The first pause before the next start is one second, and it doubles each time up to 5 minutes. Meanwhile the next voice of the configuration speaks.

How fast it has to be
---------------------
Navit asks for the prompts that will probably come within the next 10 seconds, and keeps the sound of the last ones, up to 16 MB. So the driver usually doesn't have to wait for the program. But a new route begins with a sentence that nobody could know before, and its beginning should be there after less than 0.3 seconds.

Piper
-----
``contrib/speech/piper_engine.py`` is such a program for the voices of `Piper <https://github.com/OHF-Voice/piper1-gpl>`_. It needs Python and the package ``piper-tts``:

.. code-block:: none

  python -m venv piper
  piper/bin/pip install piper-tts
  piper/bin/python -m piper_tts.download_voices en_GB-cori-high

A voice of the quality ``high`` begins with a sentence that wasn't prepared after 0.4 to 0.6 seconds on a fast PC with four threads, and needs about 220 MB of memory. Sentences are divided at their first comma for that, and a stop ends what the script is just calculating. All of a prepared sentence needs 0.5 to 2.5 seconds. Take a voice of the quality ``medium`` for a small computer, it is about three times as fast. If other sentences than the first one of a route begin late, or if the next voice of the configuration says some of them, the voice is too slow for the device.

Piper is licensed under the GNU General Public License 3.0 or later, and the script under the MIT licence. Whoever passes on both together has to do it under the licence of Piper. Neither of them is installed with Navit or a part of its programs. Each voice has a licence of its own, which is described in its file ``MODEL_CARD``. No voice comes with Navit.

You can try a program without Navit: start it in a terminal, write a line like the ones above, and send its output into a file.
