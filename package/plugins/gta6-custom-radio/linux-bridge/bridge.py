#!/usr/bin/env python3
"""Spotify on Linux for Custom Radio, with the game running under Wine or Proton.

Run it outside Wine, before or after the game starts, and leave it open while you play:
  python3 bridge.py [FOLDER] [--spotify COMMAND]
FOLDER is plugins/gta6-custom-radio/linux-bridge. It is only needed when this file is kept somewhere else.

The game and the bridge only talk through two files in that folder, mapped into memory by both sides:
  control.bin  what the game wants (play, pause, skip) and what Spotify is playing
  sound.bin    Spotify's sound, in a ring of 48 kHz stereo floats
Commands reach Spotify over MPRIS (D-Bus) and the sound comes from PipeWire. While the station plays, Spotify goes
out through a silent virtual sink, so that it is not heard twice; afterwards it returns to the normal output.
The offsets below are the ones of src/linux_bridge.hpp.
"""
import argparse
import fcntl
import json
import mmap
import os
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

try:
    import gi
    gi.require_version('Gio', '2.0')
    from gi.repository import Gio, GLib
except (ImportError, ValueError):
    sys.exit('PyGObject is missing. Fedora: python3-gobject. Arch: python-gobject. Debian and Ubuntu: python3-gi.')

MAGIC = 0x31425053
FRAMES = 1 << 16
CONTROL_SIZE, SOUND_SIZE = 688, 64 + FRAMES * 8
SINK = 'custom_radio_spotify'
NAME, OBJECT = 'org.mpris.MediaPlayer2.spotify', '/org/mpris/MediaPlayer2'
PLAYER, PROPERTIES = 'org.mpris.MediaPlayer2.Player', 'org.freedesktop.DBus.Properties'
NEXT, PREVIOUS, SHUFFLE, IN_ORDER, REPEAT_OFF, REPEAT_ON = 1, 2, 3, 4, 5, 100      # REPEAT_ON + n: n more times, 0 = until stopped


def say(*a):
    print(time.strftime('[%H:%M:%S]'), *a, flush=True)


def shared(path, size):
    f = os.open(path, os.O_RDWR | os.O_CREAT, 0o600)
    if os.fstat(f).st_size < size:
        os.ftruncate(f, size)
    m = mmap.mmap(f, size)
    os.close(f)
    return m


def pactl(*a):
    return subprocess.run(['pactl', *a], capture_output=True, text=True, timeout=5)


class Repeat:
    """The mod's "repeat this song": Spotify ignores repeat-one from outside, so the song is sent back just before it ends."""

    def __init__(self):
        self.track, self.left, self.jumped = None, 0, 0.0

    def set(self, track, times):
        self.track, self.left = track, times or -1   # -1: until stopped

    def stop(self):
        self.track = None

    def step(self, now, sp, track, pos, length, playing):
        if self.track is None:
            return False
        if track != self.track:
            self.stop()
            return False
        if playing and length > 5 and length - pos < 0.6 and now - self.jumped > 3:
            sp.call('Seek', GLib.Variant('(x)', (-int(length * 1e6),)))
            self.jumped, sp.next = now, 0
            if self.left > 0:
                self.left -= 1
                if not self.left:
                    self.stop()
        return self.track is not None


class Sound:
    """The virtual sink, Spotify's detour to it and the recording into the ring."""

    def __init__(self, page):
        self.m = page
        self.written = 0
        self.diverted = False
        self.parec = None
        self.clean_leftovers()
        r = pactl('load-module', 'module-null-sink', f'sink_name={SINK}', 'rate=48000', 'channels=2',
                  "sink_properties=device.description='Custom-Radio' priority.session=1 priority.driver=1")
        if r.returncode:
            raise SystemExit(f'could not create the virtual sink: {r.stderr.strip()}')
        self.module = r.stdout.strip()
        struct.pack_into('<IIQI', self.m, 0, MAGIC, FRAMES, 0, 0)
        self.changed = threading.Event()
        self.events = subprocess.Popen(['pactl', 'subscribe'], stdout=subprocess.PIPE, text=True, env={**os.environ, 'LC_ALL': 'C'})
        threading.Thread(target=self._listen, daemon=True).start()

    @staticmethod
    def clean_leftovers():
        for row in pactl('list', 'short', 'modules').stdout.splitlines():
            if f'sink_name={SINK}' in row:
                pactl('unload-module', row.split('\t')[0])

    def _listen(self):
        for row in self.events.stdout:
            if 'sink-input' in row and ("'new'" in row or "'change'" in row):
                self.changed.set()

    def streams(self):
        try:
            every = json.loads(subprocess.run(['pactl', '-f', 'json', 'list', 'sink-inputs'], capture_output=True, timeout=5).stdout)
        except ValueError:
            return []
        return [(s['index'], s['sink']) for s in every if s['properties'].get('application.name', '').lower() == 'spotify']

    def number(self):
        for row in pactl('list', 'short', 'sinks').stdout.splitlines():
            n, name = row.split('\t')[:2]
            if name == SINK:
                return int(n)

    def divert(self, on):
        """on: Spotify plays only inside the game. off: back to the default output."""
        if on == self.diverted and not (on and self.changed.is_set()):
            return
        self.changed.clear()
        virtual = self.number()
        for i, where in self.streams():
            if on and where != virtual:
                pactl('move-sink-input', str(i), SINK)
            elif not on and where == virtual:
                pactl('move-sink-input', str(i), '@DEFAULT_SINK@')
        if on != self.diverted:
            self.diverted = on
            say("Spotify's sound goes to the game" if on else "Spotify's sound is back on the normal output")
        if on and (self.parec is None or self.parec.poll() is not None):
            self.parec = subprocess.Popen(
                ['parec', '-d', f'{SINK}.monitor', '--raw', '--format=float32le', '--rate=48000', '--channels=2',
                 '--latency-msec=15', '--client-name=custom-radio-bridge'], stdout=subprocess.PIPE, bufsize=0)
            threading.Thread(target=self._record, args=(self.parec,), daemon=True).start()
        elif not on and self.parec:
            self.parec.terminate()
            self.parec.wait()
            self.parec = None

    def _record(self, process):
        rest = b''
        fd = process.stdout.fileno()
        while True:
            b = os.read(fd, 65536)
            if not b:
                return
            b = rest + b
            n = len(b) // 8
            rest = b[n * 8:]
            done = 0
            while done < n:
                at = (self.written + done) % FRAMES
                k = min(n - done, FRAMES - at)
                self.m[64 + at * 8:64 + (at + k) * 8] = b[done * 8:(done + k) * 8]
                done += k
            self.written += n
            struct.pack_into('<Q', self.m, 8, self.written)

    def beat(self, n):
        struct.pack_into('<I', self.m, 16, n & 0xffffffff)

    def close(self):
        try:
            self.divert(False)
        finally:
            self.events.terminate()
            pactl('unload-module', self.module)


class Spotify:
    """Remote control over MPRIS. Nothing here opens Spotify unless the game asks for it."""

    def __init__(self):
        self.p = Gio.DBusProxy.new_for_bus_sync(Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None,
                                                NAME, OBJECT, PLAYER, None)
        self.pos = self.pos_at = 0.0
        self.next = 0.0

    def open(self):
        return self.p.get_name_owner() is not None

    def call(self, method, args=None):
        try:
            self.p.call_sync(method, args, Gio.DBusCallFlags.NO_AUTO_START, 800, None)
            return True
        except GLib.Error as e:
            say(f'Spotify refused {method}: {e.message}')
            return False

    def _read(self, name):
        v = self.p.get_cached_property(name)
        return v.unpack() if v is not None else None

    def playing(self):
        return self._read('PlaybackStatus') == 'Playing'

    def song(self):
        m = self._read('Metadata') or {}
        artists = m.get('xesam:artist') or []
        return (m.get('mpris:trackid') or '', m.get('xesam:title') or '',
                ', '.join(artists) if isinstance(artists, list) else str(artists), (m.get('mpris:length') or 0) / 1e6)

    def position(self, now):
        if now >= self.next:
            self.next = now + 0.5
            try:
                r = self.p.get_connection().call_sync(NAME, OBJECT, PROPERTIES, 'Get', GLib.Variant('(ss)', (PLAYER, 'Position')), None,
                                                      Gio.DBusCallFlags.NO_AUTO_START, 300, None)
                self.pos, self.pos_at = r.unpack()[0] / 1e6, now
            except GLib.Error:
                pass
        return self.pos + (now - self.pos_at if self.playing() else 0)

    def stop(self, ctx):
        """Pause, and only return once Spotify confirms it (1.5 s at most)."""
        for i in range(15):
            if not self.open():
                return
            if i % 5 == 0:
                self.call('Pause')
            time.sleep(0.1)
            while ctx.pending():
                ctx.iteration(False)
            if i >= 2 and not self.playing():
                return

    def shuffle(self, on):
        try:
            self.p.get_connection().call_sync(NAME, OBJECT, PROPERTIES, 'Set', GLib.Variant('(ssv)', (PLAYER, 'Shuffle', GLib.Variant('b', on))),
                                              None, Gio.DBusCallFlags.NO_AUTO_START, 800, None)
        except GLib.Error as e:
            say(f'Spotify refused shuffle: {e.message}')


def spotify_command(chosen):
    if chosen:
        return shlex.split(chosen)
    if shutil.which('spotify'):
        return ['spotify']
    return ['flatpak', 'run', 'com.spotify.Client']


def text(s, size):
    b = s.encode()[:size - 1]
    return b.decode(errors='ignore').encode().ljust(size, b'\0')


def main():
    p = argparse.ArgumentParser(description='Spotify on Linux for Custom Radio. Leave it open while you play.')
    p.add_argument('folder', nargs='?', type=Path, default=Path(__file__).resolve().parent,
                   help='plugins/gta6-custom-radio/linux-bridge, if this file is kept somewhere else')
    p.add_argument('--spotify', metavar='COMMAND', help='how to open Spotify, when the game asks for it')
    a = p.parse_args()
    folder = a.folder.resolve()
    if folder.name != 'linux-bridge' or not folder.parent.is_dir():
        raise SystemExit(f'{folder} is not the linux-bridge folder inside plugins/gta6-custom-radio')
    missing = [x for x in ('pactl', 'parec') if not shutil.which(x)]
    if missing:
        raise SystemExit(f"missing: {', '.join(missing)}. Fedora and Debian: pulseaudio-utils. Arch: libpulse.")
    folder.mkdir(exist_ok=True)
    lock = open(folder / 'lock', 'w')
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit('the bridge is already running')
    c = shared(folder / 'control.bin', CONTROL_SIZE)
    sound = Sound(shared(folder / 'sound.bin', SOUND_SIZE))
    sp = Spotify()
    repeat = Repeat()
    end = threading.Event()
    for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(s, lambda *_: end.set())
    u32 = lambda o: struct.unpack_from('<I', c, o)[0]
    i32 = lambda o: struct.unpack_from('<i', c, o)[0]
    ctx = GLib.MainContext.default()
    beat = seq = 0
    game_beat, beat_at, session = u32(8), 0.0, 0
    commands = seek = 0
    activation = 0
    wanted = None             # the last wish to play that was attended to
    firm = paused_there = False
    changed_at = tried_at = 0.0
    tries = 0
    opened = False
    key, song = None, 0
    asked_at = -1e9           # the last time the game wanted music
    say('bridge ready; waiting for the game')
    try:
        while not end.is_set():
            time.sleep(0.03)
            while ctx.pending():
                ctx.iteration(False)
            now = time.monotonic()
            beat += 1
            struct.pack_into('<I', c, 128, beat & 0xffffffff)
            sound.beat(beat)
            if u32(8) != game_beat:
                game_beat, beat_at = u32(8), now
            alive = u32(0) == MAGIC and beat_at and now - beat_at < 3 and not u32(96)
            if alive and u32(4) != session:
                session, commands, seek = u32(4), u32(28), i32(20)
                say('the game opened')
            act = u32(12) if alive else 0
            if act != activation:
                if activation & 3 == 1 and wanted:
                    sp.stop(ctx)
                activation, wanted, opened = act, None, False
                key = None
            if act & 3 != 1:
                repeat.stop()
                asked_at = -1e9
                sound.divert(False)
                commands, seek = u32(28), i32(20)
                continue
            # A hiccup of the game (one frame of more than 0.3 s) makes the mod ask for a pause for an instant: not the radio stopping.
            if u32(16):
                asked_at = now
            want = now - asked_at < 0.8
            found = sp.open()
            if not found:
                if want and act & 16 and not opened:
                    opened = True
                    say('opening Spotify for the game')
                    try:
                        subprocess.Popen(spotify_command(a.spotify), start_new_session=True,
                                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    except OSError as e:
                        say(f'could not open Spotify: {e}')
                wanted = None
            else:
                playing = sp.playing()
                # The game may ask to play and pause in quick succession and Spotify takes a while to answer. So the request
                # is repeated until Spotify confirms it (firm), and only then does a change count as made by hand.
                # At the start, with the station off, firm = False pauses once whatever was already playing outside.
                if want != wanted:
                    firm = paused_there = False
                    wanted, changed_at, tried_at, tries = want, now, 0.0, 0
                settled = now - changed_at > 0.5
                if want:
                    sound.divert(True)      # before Play, so that not an instant is heard outside the game
                    if playing:
                        firm, paused_there = firm or settled, False
                    elif firm:
                        firm, paused_there = False, True      # paused in Spotify itself: respect it
                    elif not paused_there and tries < (50 if opened else 6) and now - tried_at > 0.6:
                        sp.call('Play')
                        tried_at, tries = now, tries + 1
                elif not playing:
                    firm = firm or settled
                elif firm:
                    sound.divert(False)     # started by hand with the station off: plays on the normal output
                elif now - tried_at > 0.4:
                    sp.call('Pause')
                    tried_at = now
                while commands != u32(28):
                    if (u32(28) - commands) & 0xffffffff > 16:
                        commands = (u32(28) - 16) & 0xffffffff
                    q = u32(32 + 4 * (commands % 16))
                    commands = (commands + 1) & 0xffffffff
                    if q == NEXT:
                        sp.call('Next')
                    elif q == PREVIOUS:
                        sp.call('Previous')
                    elif q in (SHUFFLE, IN_ORDER):
                        sp.shuffle(q == SHUFFLE)
                    elif q == REPEAT_OFF:
                        repeat.stop()
                    elif q >= REPEAT_ON:
                        repeat.set(sp.song()[:2], q - REPEAT_ON)
                    sp.next = 0
                total = i32(20)
                if total != seek:
                    sp.call('Seek', GLib.Variant('(x)', ((total - seek) * 1000,)))
                    seek, sp.next = total, 0
            track, title, artist, length = sp.song() if found else ('', '', '', 0.0)
            if (track, title) != key:
                key, song = (track, title), song + 1
                sp.next = 0
            pos = min(max(sp.position(now), 0.0), length) if found else 0.0
            repeating = found and repeat.step(now, sp, key, pos, length, sp.playing())
            seq += 1
            struct.pack_into('<I', c, 132, (seq * 2 - 1) & 0xffffffff)
            struct.pack_into('<IIIIdd256s256sI', c, 136, int(found), int(found and sp.playing()), song,
                             u32(148), pos, length, text(title, 256), text(artist, 256), int(repeating))
            struct.pack_into('<I', c, 132, (seq * 2) & 0xffffffff)
    finally:
        if activation & 3 == 1 and wanted:
            sp.stop(ctx)
        sound.close()
        say('bridge closed')


if __name__ == '__main__':
    main()
