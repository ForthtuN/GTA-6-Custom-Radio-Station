SPOTIFY ON LINUX
================

Under Wine or Proton the game can't reach the Spotify app. bridge.py does it from
the Linux side: it steers the Spotify that is already open and signed in, and
carries its sound into Custom. There is no login to fill in, and the game itself
needs no internet. On Windows this folder does nothing.

You need PipeWire, the Spotify app, Python 3 with PyGObject, pactl and parec:

  Fedora           sudo dnf install python3-gobject pulseaudio-utils
  Arch             sudo pacman -S python-gobject libpulse
  Debian, Ubuntu   sudo apt install python3-gi pulseaudio-utils

Open a terminal in this folder and leave this running while you play:

  python3 bridge.py

In the game, put the radio on Custom, open the radio wheel and press X (Page Down
on the keyboard) until the source is Spotify. Ctrl+C in the terminal closes the
bridge, and Spotify goes back to your normal output.

If Custom has to open Spotify itself and yours starts in an unusual way, say how:

  python3 bridge.py --spotify "/path/to/spotify"

radio.log says "the Linux bridge answers" when the two sides have found each other.
