"""NVDA synth driver for First Byte ProVoice (FBVTV32.DLL, recompiled).

NVDA is 64-bit and the engine is 32-bit, so the engine runs in
_provoice/fbvhost.exe (nvda/fbvhost.c in the ProVoice project).  This driver
sends it text over a pipe and plays the PCM it sends back.
"""

import configparser
import contextlib
import os
import queue
import struct
import subprocess
import threading
from collections import OrderedDict

import config
import nvwave
from logHandler import log
from speech.commands import IndexCommand
from synthDriverHandler import SynthDriver, VoiceInfo, synthDoneSpeaking, synthIndexReached

ENGINE = os.path.join(os.path.dirname(__file__), "_provoice")
HOST = os.path.join(ENGINE, "fbvhost.exe")
VOICES = os.path.join(ENGINE, "Voices")
DEFAULT_VOICE = "ESNB2K6D"  # US English Male #1 22kHz 16-bit
MAX_TEXT = 4000  # the engine drops a conversion of 8192 chars or more


def _voices():
	voices = OrderedDict()
	for f in sorted(os.listdir(VOICES)):
		name, ext = os.path.splitext(f)
		if ext.upper() != ".DLL":
			continue
		ini = configparser.ConfigParser(interpolation=None, strict=False)
		ini.read(os.path.join(VOICES, name + ".INI"), encoding="latin-1")
		desc = ini.get("SpeechFont", "Description", fallback="")
		name = name.upper()
		voices[name] = VoiceInfo(name, f"{desc} ({name})" if desc else name)
	return voices


def _chunks(text):
	"""Text as ANSI lines of at most MAX_TEXT bytes, split at spaces."""
	data = "".join(" " if c < " " else c for c in text).encode("cp1252", "ignore")
	while len(data) > MAX_TEXT:
		cut = data.rfind(b" ", 0, MAX_TEXT)
		if cut <= 0:
			cut = MAX_TEXT
		yield data[:cut]
		data = data[cut:]
	if data.strip():
		yield data


def _scale(percent, lo, mid, hi):
	"""NVDA's 0..100 to the engine's lo..hi, 50 to mid (the engine default)."""
	if percent <= 50:
		return lo + round(percent * (mid - lo) / 50)
	return mid + round((percent - 50) * (hi - mid) / 50)


class SynthDriver(SynthDriver):
	name = "provoice"
	description = "First Byte ProVoice"
	supportedSettings = (
		SynthDriver.VoiceSetting(),
		SynthDriver.RateSetting(),
		SynthDriver.PitchSetting(),
		SynthDriver.VolumeSetting(),
	)
	supportedCommands = {IndexCommand}
	supportedNotifications = {synthIndexReached, synthDoneSpeaking}

	@classmethod
	def check(cls):
		return os.path.isfile(HOST) and os.path.isdir(VOICES)

	def __init__(self):
		super().__init__()
		self._voiceList = _voices()
		self._voice = DEFAULT_VOICE if DEFAULT_VOICE in self._voiceList else next(iter(self._voiceList))
		self._rate = self._pitch = 50
		self._volume = 100
		self._host = None
		self._player = None
		self._sampleRate = 0
		self._voiceDirty = self._paramsDirty = True
		# cancel() bumps _gen: queued and in-flight jobs of an older generation
		# are dropped (their audio is still read from the host, just not played)
		self._gen = 0
		self._queue = queue.Queue()
		self._thread = threading.Thread(target=self._worker, name="provoice", daemon=True)
		self._thread.start()

	# ---- NVDA interface

	def speak(self, speechSequence):
		segments, text = [], []
		for item in speechSequence:
			if isinstance(item, str):
				text.append(item)
			elif isinstance(item, IndexCommand):
				segments.append((" ".join(text), item.index))
				text = []
		segments.append((" ".join(text), None))
		self._queue.put((self._gen, segments))

	def cancel(self):
		self._gen += 1
		if self._player:
			self._player.stop()

	def pause(self, switch):
		if self._player:
			self._player.pause(switch)

	def terminate(self):
		self.cancel()
		self._queue.put(None)
		self._thread.join(5)
		self._kill()
		if self._player:
			self._player.close()

	# ---- the worker thread: the only one that talks to the host or feeds the player

	def _worker(self):
		while (job := self._queue.get()) is not None:
			if job[0] != self._gen:
				continue
			try:
				self._render(*job)
			except Exception:
				log.error("provoice: synthesis failed, restarting the engine", exc_info=True)
				self._kill()

	def _render(self, gen, segments):
		self._setup()
		for text, index in segments:
			for chunk in _chunks(text):
				self._send(b"s " + chunk)
				while (n := self._read32()) > 0:
					pcm = self._read(n)
					if gen == self._gen:
						self._player.feed(pcm)
						if gen != self._gen:  # cancelled while feeding: drop what got in
							self._player.stop()
				if n < 0:
					log.error(f"provoice: speech failed (error {n})")
			if index is not None and gen == self._gen:
				# one silent sample, so the index fires when the audio before it has played
				self._player.feed(
					b"\0\0",
					onDone=lambda index=index: synthIndexReached.notify(synth=self, index=index),
				)
		if gen == self._gen:
			self._player.idle()
			if gen == self._gen:
				synthDoneSpeaking.notify(synth=self)

	def _setup(self):
		"""Start the host if needed and apply changed settings."""
		if not self._host:
			self._host = subprocess.Popen(
				[HOST],
				stdin=subprocess.PIPE,
				stdout=subprocess.PIPE,
				stderr=subprocess.DEVNULL,
				cwd=ENGINE,
				creationflags=subprocess.CREATE_NO_WINDOW,
			)
			self._voiceDirty = True
		if self._voiceDirty:
			self._voiceDirty = False
			self._send(b"v " + self._voice.encode("ascii"))
			status, rate = self._read32(), self._read32()
			if status < 0:
				raise RuntimeError(f"cannot open voice {self._voice} (error {status})")
			if rate != self._sampleRate:
				if self._player:
					self._player.close()
				self._player = nvwave.WavePlayer(
					channels=1,
					samplesPerSec=rate,
					bitsPerSample=16,
					outputDevice=config.conf["audio"]["outputDevice"],
				)
				self._sampleRate = rate
			self._paramsDirty = True  # a new voice starts at the engine defaults
		if self._paramsDirty:
			self._paramsDirty = False
			# Pitch and speed take -5..15 (default 5), but measured on several
			# voices pitch only changes within 1..13 and speed within -5..13.
			# The pause after each sentence (parameter 22, default 500 ms)
			# shrinks from 300 to 50 ms as the rate goes up.
			self._send(f"p 2 {_scale(self._pitch, 1, 5, 13)}".encode())
			self._send(f"p 3 {_scale(self._rate, -5, 5, 13)}".encode())
			self._send(f"p 22 {300 - 5 * self._rate // 2}".encode())
			self._send(f"g {self._volume}".encode())

	def _send(self, line):
		self._host.stdin.write(line + b"\n")
		self._host.stdin.flush()

	def _read(self, n):
		data = self._host.stdout.read(n)
		if len(data) < n:
			raise EOFError("fbvhost.exe exited")
		return data

	def _read32(self):
		return struct.unpack("<i", self._read(4))[0]

	def _kill(self):
		if self._host:
			self._host.kill()  # it holds no state worth a clean shutdown
			self._host.wait()
			with contextlib.suppress(OSError):  # unsent input to a dead host
				self._host.stdin.close()
			self._host.stdout.close()
			self._host = None

	# ---- settings (applied by the worker before the next utterance)

	def _get_rate(self):
		return self._rate

	def _set_rate(self, value):
		self._rate = value
		self._paramsDirty = True

	def _get_pitch(self):
		return self._pitch

	def _set_pitch(self, value):
		self._pitch = value
		self._paramsDirty = True

	def _get_volume(self):
		return self._volume

	def _set_volume(self, value):
		self._volume = value
		self._paramsDirty = True

	def _get_availableVoices(self):
		return self._voiceList

	def _get_voice(self):
		return self._voice

	def _set_voice(self, value):
		if value in self._voiceList and value != self._voice:
			self._voice = value
			self._voiceDirty = True
