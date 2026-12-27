#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
#
# Copyright 2026 Navit Team
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
# documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
# rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
# persons to whom the Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
# Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
# WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
# COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
"""Lets Navit speak with a voice of Piper.

Navit starts this program, keeps it running and talks to it as described in docs/development/speech_engine.rst: one
JSON object per line on the standard input, and audio on the standard output.

    piper_engine.py [--speaker NAME] [--threads N] VOICE.onnx

It needs Python with the package "piper-tts" (https://github.com/OHF-Voice/piper1-gpl). That is under the GNU General
Public License 3.0 or later, so whoever passes on both together has to do it under that licence. This file alone is under
the MIT licence, which fits both Piper and Navit. It isn't a part of the binaries of Navit. Each voice has a licence of
its own.
"""

import argparse
import json
import os
import queue
import sys
import threading


def load(arguments):
    import onnxruntime

    try:
        from piper_tts import PiperConfig, PiperVoice, SynthesisConfig
    except ImportError:  # before Piper 1.9.2
        from piper import PiperConfig, PiperVoice, SynthesisConfig

    with open(arguments.voice + ".json", encoding="utf-8") as file:
        settings = json.load(file)
    options = onnxruntime.SessionOptions()
    # Navit needs the processor for the map at the same time
    options.intra_op_num_threads = arguments.threads or max(1, min(4, (os.cpu_count() or 2) // 2))
    # Otherwise it takes more and more memory for the longest sentences: 500 MB after 60 prompts instead of 220 MB.
    # The sound is made up to 20 % slower, but most of it is made before somebody has to wait for it.
    options.enable_cpu_mem_arena = False
    session = onnxruntime.InferenceSession(arguments.voice, sess_options=options, providers=["CPUExecutionProvider"])
    voice = PiperVoice(config=PiperConfig.from_dict(settings), session=session)
    speaker = None
    if arguments.speaker:
        speakers = settings.get("speaker_id_map") or {}
        if arguments.speaker not in speakers:
            raise SystemExit(f"There is no speaker {arguments.speaker}, there are: {', '.join(speakers)}")
        speaker = speakers[arguments.speaker]
    language = (settings.get("language") or {}).get("code") or (settings.get("espeak") or {}).get("voice", "")

    def speak(text, speed):
        # Piper takes what is in [[ ]] for phonemes
        text = text.replace("[[", "[").replace("]]", "]")
        config = SynthesisConfig(speaker_id=speaker, length_scale=length / speed)
        for index, chunk in enumerate(voice.synthesize(text, config)):
            if index:
                yield bytes(2 * int(0.2 * chunk.sample_rate))  # a pause between two sentences
            yield chunk.audio_int16_bytes

    length = voice.config.length_scale or 1.0
    return speak, voice.config.sample_rate, language


def main():
    parser = argparse.ArgumentParser(description="Lets Navit speak with a voice of Piper")
    parser.add_argument("voice", help="the file VOICE.onnx, VOICE.onnx.json has to be beside it")
    parser.add_argument("--speaker", help="the name of a speaker, if the voice has several ones")
    parser.add_argument("--threads", type=int, default=0, help="how many are used, at most 4 if this is missing")
    arguments = parser.parse_args()

    # Nobody else may write between the audio, for example a library with a warning
    output = os.fdopen(os.dup(1), "wb")
    os.dup2(2, 1)

    def send(header, data=b""):
        output.write(json.dumps(header).encode() + b"\n" + data)
        output.flush()

    requests = queue.Queue()
    stopped = set()

    def read():
        for line in sys.stdin.buffer:
            request = json.loads(line)
            if "stop" in request:
                stopped.add(request["stop"])
            elif "say" in request:
                requests.put(request)
        # Navit is gone. The other thread may be in the middle of a sentence.
        os._exit(0)

    speak, rate, language = load(arguments)
    # the first sentence takes longer than the others
    for _ in speak("Navit.", 1.0):
        pass
    # Not earlier: on Windows, no library can be loaded while a thread waits for the standard input
    threading.Thread(target=read, daemon=True).start()
    send({"speech": 1, "rate": rate, "channels": 1, "language": language})

    while True:
        request = requests.get()
        number = request["say"]
        end = {"end": number}
        try:
            if number not in stopped:
                for data in speak(request["text"], request.get("speed", 1.0)):
                    if number in stopped:
                        break
                    send({"audio": number, "bytes": len(data)}, data)
        except Exception as error:  # a text that Piper can't read doesn't end the program
            end["error"] = str(error)
        stopped.discard(number)
        send(end)


if __name__ == "__main__":
    main()
