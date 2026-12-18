"""Runs the NVDA driver outside NVDA, against the staged add-on (run
`sh nvda/build.sh` first), with NVDA's modules stubbed.

    python nvda/test_provoice.py
"""

import os
import sys
import time
import types
import unittest

STAGE = os.path.join(os.path.dirname(__file__), "..", "build", "nvda", "stage", "synthDrivers")


class Player:
	def __init__(self, channels, samplesPerSec, bitsPerSample, outputDevice):
		self.rate, self.data, self.stops = samplesPerSec, bytearray(), 0
		players.append(self)

	def feed(self, data, onDone=None):
		self.data += data
		if onDone:
			onDone()

	def stop(self):
		self.stops += 1

	idle = close = pause = lambda self, *a: None


class Notifier:
	def __init__(self):
		self.calls = []

	def notify(self, **kw):
		self.calls.append(kw)


class IndexCommand:
	def __init__(self, index):
		self.index = index


class SynthDriver:
	VoiceSetting = RateSetting = PitchSetting = VolumeSetting = staticmethod(lambda: None)

	# NVDA's auto-properties: x reads _get_x(), assigning calls _set_x()
	def __getattr__(self, name):
		if name.startswith("_"):
			raise AttributeError(name)
		return getattr(self, "_get_" + name)()

	def __setattr__(self, name, value):
		setter = getattr(type(self), "_set_" + name, None)
		if setter:
			setter(self, value)
		else:
			object.__setattr__(self, name, value)


players = []
indexReached, doneSpeaking = Notifier(), Notifier()
stubs = {
	"config": {"conf": {"audio": {"outputDevice": "default"}}},
	"nvwave": {"WavePlayer": Player},
	"logHandler": {"log": types.SimpleNamespace(error=lambda *a, **k: print("log.error:", *a))},
	"speech": {},
	"speech.commands": {"IndexCommand": IndexCommand},
	"synthDriverHandler": {
		"SynthDriver": SynthDriver,
		"VoiceInfo": lambda id, name: types.SimpleNamespace(id=id, displayName=name),
		"synthIndexReached": indexReached,
		"synthDoneSpeaking": doneSpeaking,
	},
}
for name, attrs in stubs.items():
	sys.modules[name] = types.SimpleNamespace(**attrs)
sys.path.insert(0, STAGE)
import provoice  # noqa: E402


def wait(synth):
	synth._queue.put(("sync",))  # a job of no generation: skipped, then marks the queue
	while not synth._queue.empty():
		time.sleep(0.01)
	time.sleep(0.2)


class DriverTest(unittest.TestCase):
	def setUp(self):
		players.clear()
		indexReached.calls.clear()
		doneSpeaking.calls.clear()
		self.synth = provoice.SynthDriver()

	def tearDown(self):
		self.synth.terminate()

	def test_voices(self):
		voices = self.synth.availableVoices
		self.assertEqual(len(voices), 36)
		self.assertIn("US English Male #1 22kHz", voices["ESNB2K6D"].displayName)
		self.assertEqual(self.synth.voice, "ESNB2K6D")

	def test_speak_indexes_and_done(self):
		self.synth.speak(["Hello world.", IndexCommand(1), "Second part.", IndexCommand(2)])
		wait(self.synth)
		self.assertEqual([c["index"] for c in indexReached.calls], [1, 2])
		self.assertEqual(len(doneSpeaking.calls), 1)
		self.assertEqual(players[-1].rate, 22050)
		self.assertGreater(len(players[-1].data), 22050)  # over half a second of speech

	def test_voice_change_and_rate(self):
		self.synth.speak(["Hello."])
		wait(self.synth)
		slow = len(players[-1].data)
		self.synth.voice = "ESNB1K8"
		self.synth.rate = 100
		self.synth.speak(["Hello."])
		wait(self.synth)
		self.assertEqual(players[-1].rate, 11025)
		fast = len(players[-1].data) * 2  # same duration at 22050 Hz
		self.assertLess(fast, slow * 0.6)

	def test_volume(self):
		self.synth.volume = 0
		self.synth.speak(["Hello."])
		wait(self.synth)
		self.assertTrue(players[-1].data)
		self.assertFalse(any(players[-1].data))

	def test_cancel_drops_queued_speech(self):
		self.synth.speak(["Hello."])
		wait(self.synth)
		before = len(players[-1].data)
		self.synth.cancel()
		gen = self.synth._gen
		self.synth._gen = gen - 1  # a job queued before the cancel
		self.synth.speak(["This should never be heard."])
		self.synth._gen = gen
		wait(self.synth)
		self.assertEqual(len(players[-1].data), before)

	def test_odd_text(self):
		long = "word " * 3000  # over the engine's 8K limit: split
		self.synth.speak(["", "\x00\n\t", "café 中文", long[:100]])
		wait(self.synth)
		self.assertEqual(len(doneSpeaking.calls), 1)
		chunks = list(provoice._chunks(long))
		self.assertGreater(len(chunks), 3)
		self.assertTrue(all(len(c) <= provoice.MAX_TEXT for c in chunks))

	def test_scale(self):
		self.assertEqual([provoice._scale(p, -5, 5, 13) for p in (0, 25, 50, 75, 100)], [-5, 0, 5, 9, 13])

	def test_host_restarts(self):
		self.synth.speak(["Hello."])
		wait(self.synth)
		self.synth._host.kill()
		self.synth._host.wait()
		self.synth.speak(["Hello."])  # fails, restarts the host
		self.synth.speak(["Hello again."])
		wait(self.synth)
		self.assertEqual(len(doneSpeaking.calls), 2)


if __name__ == "__main__":
	unittest.main()
