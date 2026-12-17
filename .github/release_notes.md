GTA6 Custom Radio adds your own **Custom** station to GTA VI's radio wheel (PC, game version 1.0.2.1, VISE).
Play your own music (MP3, FLAC, WAV, OGG, MP4 / M4A / AAC, WMA), YouTube / YouTube Music playlists, SoundCloud links, your Plex or Subsonic server, Spotify, Apple Music or TIDAL on it.

### New in 1.9.1

**Built for VISE 0.7.1.** Still runs on VISE 0.4.0 and newer.

**Fixes**

- **Controls and song bar off screen.** When the game renders at a higher resolution than its window, the mod drew its HUD at the game's size, so the controls and bar ended up on the far right or off screen. It now uses the size VISE draws at. Fixes issue #66, reported by xCrimin4L, and issue #90, reported by afflictionz96-ui.
- **Crash at start.** The mod could hook the game's frame twice and end up calling itself, crashing the game right away. Fixes issue #86 (Larp 1.3.1), reported by timmmyyyyyyy.
- **Custom on a bicycle.** A bicycle has no radio of its own, so riding one now counts as being on foot: headphones keep playing Custom and the wheel controls work. Fixes issue #87, reported by vendetta7v7, and issue #85, reported by VariAres325.
- **No more cut-outs on Custom** (thanks to gcardoso93, PR #82, and MathGus, PR #75). Custom's hidden game track is now one long show, so it rarely changes, and when it does your music carries on without a gap. Turning the radio on buffers first, and Spotify stays in step. Fixes issue #30, reported by CladInShadows99.
- **YouTube titles in your language, and umlauts.** Titles come in the language Windows uses, and accented letters (ä, ö, ü, é) show correctly in the Now Playing card. Issue #81, reported by WulfmanGer.
- **Repeat on a shared button** (thanks to FallenShoe01, PR #76). Holding a button that repeat shares with the wheel turns repeat on once instead of on and off again. Repeat has its own hold time (`repeat_hold_seconds`), and the controls presets now set every repeat shortcut.

**New**

- **Cover art in the Now Playing card** (thanks to Lem4d, PR #78), from the song file, YouTube, Plex, Spotify, Apple Music or TIDAL. Issue #77, requested by Lem4d.
- **Subsonic servers** (thanks to jurrebuunk, PR #92): Navidrome, Gonic, Airsonic and others as a source, set up in `subsonic.ini`.
- **Off logo** (thanks to jurrebuunk, PR #91). Put `logo-off.png` next to your logo and the wheel shows it while Custom isn't playing.
- **Spotify in the car for `game_sound=0`** (thanks to PsyliSapien, PR #89): optionally pick Spotify every time you get in a car, keep it paused across cars, and double-tap Y as you get out to keep hearing it near the car. All off unless you turn them on, except double-tap Y.
- **Kerosene and Custom Radio together.** The installer can now install Kerosene through VISE, so both load from the same launcher: answer **y** when it asks (it's no unless you do), or use `/kerosene`. If Kerosene's own installer already replaced VISE's loader, which stops VISE and Custom Radio from loading, the installer offers to put VISE's back. Issue #59, requested by willbasic, and issue #79, reported by CladInShadows99.

**Updating:** Close the game and run this release's installer. Choose **[1] Install / Update**. If you already have **VISE 0.4.0 or newer**, choose **[2] Custom Radio only** at the VISE prompt. Your music, settings and links stay in place; the new settings are added to `radio.ini` with their defaults. [Installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.9.1/README.md#install-or-update)

<details>
<summary>Previous release (1.9.0)</summary>

### New in 1.9.0

**Built for VISE 0.6**

- **Settings save again on VISE 0.6.** VISE 0.6 stops running mods while the pause menu is open, so changes made in **Pause → Custom Radio Settings** were thrown away and some settings couldn't be selected. The settings page now keeps working while the game is paused. Fixes issue #70 (settings not saving), reported by 123vrt, and issue #64 (can't turn off Spotify), reported by FumikoAki.
- **Rename your station with a controller.** **Station name** now has the same **Character** picker as the number settings: choose a character, then **Insert character**. Typing on the keyboard and **Paste name** still work.
- Built with the VISE 0.6.2 SDK. Still runs on VISE 0.4.0 and newer. The installer installs the latest VISE for new setups.

**New**

- **Synced lyrics** (thanks to seangit78, PR #74). Turn on **Appearance → Show lyrics** to see the line being sung at the bottom of the screen, for every source on Custom. Lyrics come from LRCLIB. It's off by default. Position, size and colours can be changed in `radio.ini`.
- **SoundCloud links.** Add a SoundCloud track, set or artist page the same way as a YouTube link (**Sources → YouTube Links → Add copied link**, or in `youtube.txt`). Songs are played and saved like YouTube songs. Issue #52, requested by Based666.
- **Spotifast** works as the Spotify source. Issue #65, requested by willbasic.
- **Spotify and TIDAL from the Microsoft Store** are found now. They were hidden as "not installed". Fixes issue #62, reported by nopr0bl3m.
- **SHADDER** runner support in the installer. Issue #61, requested by ruanzera1.
- **Repeat has its own button in the controls presets** (thanks to FallenShoe01, PR #69). The Xbox, DualSense and Automatic presets repeat on a held **X / Square** on the radio wheel, and the Keyboard preset on **[**, so repeat no longer shares R3 with play / pause. The Custom preset keeps your own bindings.
- **Linux / Proton** (thanks to MathGus): no more crash at startup and readable HUD text (PR #71), and Spotify on Linux through a small helper program (PR #73, see `linux-bridge\README.txt`).

**Fixes**

- **Custom only plays for radios that are really on Custom** (thanks to MathGus, PR #72). Cars and places with Custom turned off in the world no longer play your music. Fixes issue #53, reported by poobguy7.
- **Music jumping ahead after a short cut.** When the game switches Custom's song, your music now carries on from where it was. Should help issue #30 (music cuts out momentarily), reported by CladInShadows99.

**Updating:** Close the game and run this release's installer. Choose **[1] Install / Update**. If you already have **VISE 0.4.0, 0.5.x or 0.6.x**, choose **[2] Custom Radio only** at the VISE prompt. Your music, settings and links stay in place; the new settings are added to `radio.ini` with their defaults. [Installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.9.0/README.md#install-or-update)

</details>

<details>
<summary>Previous release (1.8.0)</summary>

### New in 1.8.0

**New sources**

- **Apple Music** (thanks to kacperkaluza, PR #45). Turn it on under **Sources**. The Apple Music app or web player plays on Custom, heard through the game like your own music, with its own settings under **Advanced → Apple Music**.
- **TIDAL** (thanks to Gotischer, PR #43). The TIDAL app plays on Custom the same way. Fixes issue #41 (TIDAL support?), requested by PS1. Streaming sources whose app isn't installed are now hidden.

**Repeat a song** (issue #57, requested by Andrejkrutoi)

- **Hold R3 on the radio wheel** for 2 seconds to repeat the song that's playing. Hold it again to stop. Skipping to another song or changing source stops it too.
- **Repeat times** on the first Settings page sets how many more times it plays (default 1; 0 = until you stop it). Then the next song plays.
- Works on local music, YouTube, Plex, Spotify, Apple Music and TIDAL.
- R3 can share with play / pause (the Xbox, PlayStation and Automatic presets put play / pause there): a quick press plays or pauses, a hold repeats.
- Optional keyboard and anytime controller buttons for it under **Controls** and **Advanced**.

**Controls presets** (thanks to FallenShoe01, PR #58)

- **One setting for every shortcut.** Choose **Controls preset** at the top of **Settings → Controls** (Automatic, Xbox, DualSense or Keyboard), then restart the game. Custom, the default, keeps your own bindings. It's also `controls_preset` in `radio.ini`.
- **Built for the hold D-pad Left wheel.** The controller presets keep everything under your right thumb: tap Menu / View (Options / Create) for the next or previous song, hold them for 4 seconds for the next or previous source, hold RS (R3) for 2 seconds to play or pause, and use Y / B (Triangle / Circle) for volume. The D-pad, bumpers and A / Cross stay with the game.
- **Adjustable hold times** under **Controls → Controller - Radio wheel**, next to the new hold buttons, and the controls box shows them, for example **Next source (hold 4s)**. Holds work in a car and on foot, with headphones or at a speaker.
- **Keyboard preset for any keyboard.** `=` / `-` songs and `.` / `,` sources (GTA V's song and station keys), **P** play / pause, `0` / `9` volume, O / U seek. No Pause, Home, End or Page keys needed, so it works on 60% keyboards, and it stays clear of the Vodka runner's keys.
- **`auto` follows your device.** Keyboard keys and controller buttons work together, and the controls box switches to the device you used last. The `keyboard` preset no longer shows R2 / L2 in the controls box or beside the seek bar.

**YouTube preload** (thanks to FallenShoe01, PR #58)

- **Preload** under **Advanced → YouTube** saves a big playlist's upcoming songs as soon as its source starts, so skipping plays at once instead of waiting for each song to stream. Choose **Songs** (how many) or **Size** (how much, up to your cache size), and the mod then goes back to saving just the next few songs. Songs you already have count toward it.
- **Shuffle and Custom on/off stay yours.** Presets no longer lock them: assign a key or button any time.
- **No more flickering wheel in the car.** At a low frame rate the car wheel overlay closed and reopened several times a second, and wheel taps were sometimes lost. It now stays open while the game shows the wheel.
- **Volume keys show the volume.** The bar appears on the open wheel, or a short note when it's closed.
- **Keyboard keys with headphones.** On foot, song, source and pause keys no longer get ignored for a few seconds between songs.
- `radio.log` now shows how long each YouTube download took, or why it failed: `youtube: saved … in 6.2 s (4.1 MiB)`.

**More new things**

- **Separate Custom Radio chance for cars and for places.** `car_share` and `place_share` in `radio.ini` set how often passing cars and shops / bars / clubs play Custom (0-100). Unset, both follow `world_share` as before. Requested in issue #55 by etrashbin1-stack.
- **Shortcuts in the music folder.** Put a Windows shortcut to a folder kept elsewhere in `music` and its songs play on Custom, without copying them. Up to 100,000 songs now (was 20,000). Fixes issue #49 (local files not pulling), reported by henrythe12.
- **"Shuffle on / off" shows on screen** when you press the shuffle button. Issue #56, asked by poobguy7: shuffle can be toggled with `key_shuffle` / `pad_shuffle` (Settings → Controls).
- **Runs under Kelvaroq** too (thanks to Gotischer, PR #44).

**Fixes**

- **Music cutting out for a few seconds and coming back.** Custom's music is now kept flowing to the game by how much the game has left, not by Windows' audio device, so a stall in the device no longer starves it. Fixes issue #30, reported by CladInShadows99.
- **Custom didn't start when you turned it on**, and Spotify didn't start at a speaker on foot (thanks to Gotischer, PR #44). Fixes issue #36, reported by noRynx; should also fix issue #48 (Spotify playback doesn't continue), reported by poobguy7.
- **Controls box and Now Playing card missing with `renderer=window`** (fullscreen, or when the game isn't the active window). They now draw through VISE's own HUD. Fixes issue #37, reported by ylbela; may also help issue #60 (radio wheel HUD going wrong next to the WorldSmith mod menu), reported by xHeuZx.
- **Spotify stayed paused** after you paused and played again quickly. It plays again now.
- **One press, one change:** a button set as both the anytime and the wheel play / pause no longer pauses and plays again at once.
- **Linux / Proton:** the game counts as focused under Wine, and the plugin now builds with GCC / Clang toolchains for Wine (thanks to Tyaaa-aa, PR #38 and PR #39). Part of issue #33.

**Updating:** Close the game and run this release's installer. Choose **[1] Install / Update**. If you already have **VISE 0.4.0 or 0.5.x**, choose **[2] Custom Radio only** at the VISE prompt. Your music, settings and links stay in place; the new settings are added to `radio.ini` with their defaults. [Installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.8.0/README.md#install-or-update)

</details>

<details>
<summary>Previous release (1.7.3)</summary>

### 1.7.3 — Native radio settings on VISE 0.5.0

- Open **Pause → Custom Radio Settings** after your save loads. On VISE 0.5.0 the radio now uses the game's settings screen instead of the separate panel when the native screen is available.
- The radio waits for the first game script tick before adding its entry. This avoids a loading crash seen when registering the entry during startup.
- **Back** returns to **Custom Radio Settings**. Select it again without closing Pause. The ordinary **Settings** entry still opens the game's preferences.

**Updating:** Close the game and run this release's installer. Choose **[1] Install / Update**. If you already have **VISE 0.4.0 or 0.5.0**, choose **[2] Custom Radio only** at the VISE prompt. You don't need to switch VISE versions. Your music, settings and links stay in place. [Installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.7.3/README.md#install-or-update)

</details>

<details>
<summary>Previous release (1.7.2)</summary>

### 1.7.2 — VISE compatibility, radio HUD and installer fixes

**Choose whether to update VISE.** On standalone runners, close the game and select **[1] Install / Update**. After you pick the runner folder, setup asks what to install:

- **[1] VISE and Custom Radio** checks for the latest VISE release. Choose this for a fresh setup.
- **[2] Custom Radio only** leaves your VISE version, settings and input plugins alone. For command-line installs, add `/skipvise`.
- **Enter** keeps VISE if setup finds any of its files. If setup warns that VISE is incomplete, don't rely on Enter. Install a compatible loader first. The radio was tested with **VISE 0.4.0**.

On Frontier, leave the integrated host enabled and turn off the built-in radio before installing this one. There's no second VISE prompt.

**Pause menu and radio display**

- Custom Radio Settings can share the pause menu input handler with VISE 0.4.0. If another provider owns the settings screen, use the button at the lower left while paused.
- Now Playing and the controls legend keep their usual size and lower-left position when there's room. They move up to clear the map and vehicle panel when needed.
- The wheel display can switch to a separate window if VISE stops drawing it. If the display disappears, save the `radio HUD:` lines from `radio.log`. The mod now also keeps the previous non-empty session as `radio.log.1`.
- YouTube Links now explains that videos and playlists must be **public or unlisted**, not private.

**Updating:** Extract the whole ZIP outside your runner folder and run its installer, or use the standalone installer for the latest public release. Updates keep your settings, music and links. The new [installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.7.2/README.md#install-or-update) and the ZIP's `README.txt` cover both options.

The build now checks pause-menu compatibility against the pinned VISE 0.4.0 source. This doesn't test future VISE versions. Audio cuts, crackling and Linux/Proton compatibility remain under investigation.

</details>

<details>
<summary>Previous releases (1.7.1 and 1.7.0)</summary>

### 1.7.1 hotfix — Custom Radio not loading

The 1.7.0 download was built with a development version of the VISE SDK. On stable VISE 0.4.0
the station and settings could be missing, with no `radio.log` and an `abi_mismatch` in `vise.log`.

**Close the game and run this release's installer → [1] Install / Update.** You can keep
VISE 0.4.0, your settings and your music. If you use the ZIP, download the new one:
the installer inside the old ZIP will reinstall 1.7.0.

Builds now use the pinned stable SDK and test the plugin against VISE's 1.1 interface before publishing.

### New in 1.7.0

**Pause → Custom Radio Settings** is right below Settings. Change the volume, rename your station,
rebind a control or manage your music without leaving the game. Back takes you to the same pause
menu entry. If your runner already uses the settings screen, look for the button at the lower left
while paused.

- **Your library:** open Sources → Local Files to browse songs or open the music folder. Removing
  a track moves it to `removed-music`; move it back to `music` to restore it. Under YouTube Links
  you can add, retry and remove links without deleting cached songs.
- **Your settings:** sliders and switches save automatically. Restore default resets one setting;
  Restore all resets just the current tab. The [settings guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.7.1/SETTINGS.md)
  lists all 51 in-game settings and the 36 options available only in `radio.ini`.
- **Radio wheel and speakers:** on Custom, use D-pad Up / Down to skip songs. Hold U / O or
  LT / RT (L2 / R2) to seek backward / forward on supported tracks. The controls panel shows your
  bindings. The new HUD includes Cyrillic fonts and keyboard, mouse, Xbox and PlayStation icons.
- **Volume and Spotify:** Custom and the game's stations remember their own volume after a restart.
  On a normal exit or when you switch sources, the mod restores the Spotify mixer levels it changed,
  without undoing later manual changes. Loading a save alone no longer starts Spotify.
- **Playback:** Custom remembers the right playlist even if two have the same name. Adding or
  removing music no longer reshuffles the remaining queue. Equivalent YouTube links count once.
- **Fresh installs:** Radio Clock starts on, switching apps doesn't pause music by default, and
  **- / =** adjust Custom volume. F8 and the anytime controller shortcuts start unassigned.
  Your own logo takes priority over the bundled CUSTOM artwork.

### Installing or updating

Close the game. Download **Install-GTA6-Custom-Radio.cmd** from this release and choose
**[1] Install / Update**, or extract the whole ZIP and run the installer inside it.
The standalone installer fetches the latest release; the ZIP installs its own version.

**Coming from 1.6.x?** Use the new installer, not an older copy or just the ASI. Older installers
can miss the new fonts and icons. Updating keeps your settings, bindings, music, links and personal
theme files. On Frontier, turn off the built-in radio first and leave the integrated host enabled.
See the [installation guide](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v1.7.1/README.md#install).

</details>

<details>
<summary>Previous releases (1.6.2 and earlier)</summary>

### 1.6.2 (hotfix)

- **No more crackling on Spotify.** Spotify's sound reaches the game live, as fast as it plays, while the
  game reads its radio sound ahead of what you hear. When it read past what had arrived, the missing bits
  became tiny gaps, again and again: crackling, worse on slower PCs. Spotify's sound now has more room
  (it plays about half a second behind the Spotify app), and if Custom's sound ever runs short it waits a
  moment to fill up again, so you hear at most one short gap instead of crackling. Issue #24, reported by
  neuu0.

**Updating from 1.6.1:** replace `gta6-custom-radio.asi`, or run the installer. Nothing else changes.

### New in 1.6.1

- **The "Now playing" card shows on every station, not just Custom.** It now also pops up when you turn the
  car radio on (also when you get in a car with the radio playing), when you switch stations on the
  radio wheel, and when you switch Custom's music source, with the song and artist of whatever plays:
  Custom's song or the game station's. When a
  game station is on talk, an ad or the DJ, no card shows. Skipping songs on Custom still shows it as in
  1.6.0. `now_playing=0` in `radio.ini` turns it off.

**Updating from 1.6.0:** replace `gta6-custom-radio.asi`, or run the installer.

### New in 1.6.0

- **Plex Media Server.** Your Plex music playlists (or your whole Plex music library) become music sources
  on Custom, with each song's title and artist on the wheel. Songs come from your server in their own
  format and play like your own files, with song loudness and the in-game sound. Start the game once, then
  fill in `server=` and `token=` in the new `plex.txt` (it says how to find your token) and restart. See
  "Plex" in `README.txt`. Issue #18, requested by Azzhoe.
- **Spotify plays through the game again.** It was heard straight from Windows, at full volume, with no
  muffling when the car door closes and no fading with distance. Spotify opens a new sound stream when it
  starts playing, and the mod only turned down the one it found first; it now keeps every one of them
  turned down, on every output device. Issue #22, reported by grayvoices.
- **Add and remove music while you play.** Songs copied into the `music` folder join Custom a few seconds
  later, and songs deleted from it drop out (the song that plays can be deleted too: it plays to its end).
  Edits to `youtube.txt` count right away as well: a link you put in becomes a source, and a link you take
  out leaves Custom. Thanks to Switchbladd (PR #20, PR #19).
- **"Now playing" card.** When you skip to the next or previous song, the song and its artist show for a
  few seconds at the bottom left, above the vehicle's name. `now_playing=2` shows it for every new song,
  `0` turns it off.
- **A louder, better volume range.** The default volume is now 90, about as loud as the game's own
  stations (it was 35, far below them), and every step of the slider changes the loudness evenly. If your
  `radio.ini` still says `volume=35`, change it to `volume=90`. Issue #21, reported by Switchbladd.
- **Controllers on Larp 1.3.** Larp 1.3 reads controllers itself (through SDL3), so the mod's controller
  buttons did nothing there; it now reads them the same way. Every connected Xbox controller counts too,
  not only the first.
- **WMA files, the Spotify web player, and the Radio clock** (thanks to Switchbladd, PR #19). WMA songs play
  from the `music` folder; the Spotify web player is found reliably; and with `radio_clock=1`, Custom's
  music "keeps playing" while you listen to something else, so coming back skips ahead like a real station.
- **No more crash when Spotify or another player closes or changes song at a bad moment** (thanks to
  Mbappinho, PR #23).
- **YouTube songs start faster:** Custom downloads the next one ahead (thanks to Switchbladd, PR #20).

**Updating from 1.5.x:** replace `gta6-custom-radio.asi`, or run the installer. The new settings are added
to your `radio.ini` automatically. The add-link key (`key_add_youtube`) is gone: put links in `youtube.txt`
instead, also while you play.

### New in 1.5.1

- **MP4, M4A and AAC music files** play on Custom: put them in your `music` folder like your other songs.
  MP4 videos work too, Custom plays their sound. Title and artist come from the files' tags, and song
  loudness (ReplayGain tags or measured) works for them as well. Windows decodes these files itself, so
  nothing extra is downloaded (Windows "N" editions need Microsoft's free Media Feature Pack).
- **An installer:** `Install-GTA6-Custom-Radio.cmd` (a separate download on this page, and in the zip).
  Close the game, double-click it and pick your runner folder: it installs or updates VISE to its latest
  version (with VISE's own installer) and installs or updates this mod. Your `radio.ini`, YouTube links,
  music, logo and cache are kept. Run it again any time to update both.

**Updating from 1.5.0:** replace `gta6-custom-radio.asi`, or run the installer.

### New in 1.5.0

- **Songs play at the same loudness (ReplayGain).** Quiet and loud songs in your music folder and your
  YouTube playlists are evened out, so no song is hard to hear and none blasts. Custom uses a song's
  ReplayGain tag when it has one, otherwise it measures the song once in the background and remembers the
  result (`loudness.txt`). A limiter keeps songs that are turned up from distorting. Spotify already does
  this itself. Fixes issue #14 (a ReplayGain function), requested by Mr-Zenix.

  **To change it:** close the game, open `plugins\gta6-custom-radio\radio.ini` in Notepad and change:
  - `level_target=-12`: how loud songs are brought, in LUFS. Higher is louder (`-10`), lower is quieter
    (`-16`).
  - `level_mode=track`: or `album`, to keep the loud and quiet songs of an album that has album
    ReplayGain tags.
  - `level_songs=1`: `0` turns it off.

  See "Song loudness" in `README.txt`.
- **The DJ's end-of-song lines are muted reliably again.** 1.4.0 could let one play now and then. Horns,
  car alarms and sirens still play normally. Follow-up to issue #13 (car horn doesn't play sound on
  Custom), reported by xRunePT.

**Updating from 1.4.0:** replace `gta6-custom-radio.asi`. The new settings are added to your `radio.ini`
automatically. Updating from an older version: also replace `dj-index.lsix` in `plugins\gta6-custom-radio\`.

### New in 1.4.0

- **Other cars and places can play Custom** (thanks to Switchbladd, PR #11). Other drivers, shops, bars and
  parked cars sometimes pick Custom and play your music. `world_share` sets how often (default `10`, in
  percent), `world_genre` can give Custom a genre instead, and `world_genre=none` turns it off. Needs the
  in-game sound (`game_sound=1`).

  **To change how often:** close the game, open `plugins\gta6-custom-radio\radio.ini` in Notepad, find
  `world_share=10` and change the number to the percent you want (`5` = rarely, `25` = about 1 in 4,
  `50` = about half, `100` = every car and place that picks a station). Save and start the game. To turn
  it off, change `world_genre=any` to `world_genre=none`. See "How often other cars play Custom" in
  `README.txt`.
- **Loud songs no longer distort** with `music_boost` at high volume (thanks to Switchbladd, PR #11). The
  limiter now briefly turns loud peaks down instead of bending the sound.
- **YouTube songs that weren't downloaded yet play again** (thanks to gcardoso93, PR #10). YouTube started
  refusing the old way of fetching them (HTTP 403), so only cached songs played. Controls also keep working
  while a song loads, YouTube sources start faster and scrubbing ahead no longer restarts the download.
- **Custom plays your music on vodka** and other runners that decode the game's audio on their own threads
  (thanks to JaredWogan, PR #12). Before, you heard the game's own song with your song's name on the wheel.
  Fixes issue #15 (the game's radio music doesn't get replaced), reported by il0s-yes.
- **Horns, car alarms and sirens are heard while Custom plays.** The DJ silencer was muting them: part of
  its list was the game's horn and alarm sounds, not the DJ. Only the DJ's own end-of-song lines are
  silenced now. Fixes issue #13 (car horn doesn't play sound on Custom), reported by xRunePT.

**Updating from 1.3.4:** replace `gta6-custom-radio.asi`, and replace `dj-index.lsix` in
`plugins\gta6-custom-radio\` with the new one. The new settings are added to your `radio.ini` automatically.

### 1.3.4 (hotfix)

- **The volume on the radio wheel controls Spotify again.** Switching sources quickly could leave Spotify
  playing at full volume straight from the app, out of reach of the wheel's volume.
- **Turning the car radio off and on again on Custom plays your music.** Before, the game's own song could
  play instead when the radio came back on partway through a song.
- **A pause ends when you switch the music source or turn the radio back on**, so Custom doesn't stay
  silent. Pressing play still works too.

**Updating from 1.3.3:** replace `gta6-custom-radio.asi`. Nothing else changes.

### 1.3.3 (hotfix)

- **Custom is louder.** I noticed the music got quieter after the previous version: with the in-game sound
  (`game_sound=1`), the game plays Custom at its own radio level, which is lower than the mod's own player.
  Custom now gets +6 dB through the game, with a limiter so loud songs don't distort. Change it with
  `music_boost` in `radio.ini` (higher = louder, `0` = off).

**Updating from 1.3.2:** replace `gta6-custom-radio.asi`. The new setting is added to your `radio.ini` automatically.

### 1.3.2 (hotfix)

- **Works on Larp-Nerr V4.1.** The mod now finds the game when Nerr's "no vignette when aiming or moving
  fast" option is on. Before, it couldn't, and the game got stuck on a black screen while loading.
  Fixes issue #8 (black screen on Larp-Nerr v4.0+), reported by xRunePT.
- **Spotify no longer picks up other apps' players.** Apps that show web pages inside themselves (like the
  OBS replay viewer, Discord or Teams) were taken for the Spotify web player. They're ignored now, so the
  Spotify source opens the Spotify app as it should.

**Updating from 1.3.1:** replace `gta6-custom-radio.asi`. Nothing else changes.

### 1.3.1 (hotfix)

- **DualSense / DualShock 4 buttons now work with the mod when another Xbox-style controller is present**,
  such as the virtual one from `vise-mnk.asi` (bundled with VISE). Before, the mod only read that virtual
  controller, so buttons like Square on the radio wheel did nothing. Fixes issue #7 (DualSense buttons and M&K break
  with vise-mnk on Larp), reported by gcardoso93.
- **Larp users:** rename `plugins\vise-mnk.asi` to `vise-mnk.asi.off`. Larp has its own mouse-and-keyboard
  controls (F10 → Controls), and vise-mnk adds a second set on top, which makes mouse, keyboard and
  controller input act strangely. Updating VISE may put the file back; rename it again if so. Also from
  issue #7, reported by gcardoso93.

**Updating from 1.3.0:** replace `gta6-custom-radio.asi`. Nothing else changes.

### 1.3.0 fixes

- With VISE's overlay off, the fallback window now shows the controls box and source-name notification.
- Starting the game no longer pauses Spotify just because it was the last source. A manual pause in Spotify is respected.
- Selecting Spotify clears its mixer mute. If the desktop app was turned down for capture, the mod tries to reset it to full volume on exit and recover it after an interrupted capture.
- Settings and YouTube comments refer to the configured source and volume controls instead of assuming Xbox buttons.

### 1.3.0 additions

- **Your own logo on the radio wheel** (thanks to Switchbladd): put a square picture named `logo.png` (ideally 256x256; PNG, JPG, BMP, GIF or TIFF) in `plugins\gta6-custom-radio\` next to `radio.ini` and restart the game. Delete it to go back to the normal logo.
- **In-game audio for Custom:** your files, YouTube and Spotify desktop can sound like the game's car radio, with direction, distance and muffling.
- **World radios and speakers** can play Custom, with song info, a logo, progress and playback controls in supported speaker menus.
- **Music-only Custom** in game-audio mode: no ads or talk, plus silencing for matching DJ intros and outros.
- **Spotify desktop capture** on supported Windows builds, with automatic level balancing and a `spotify_boost` setting.
- **Direct PlayStation input** for DualSense, DualSense Edge and DualShock 4 (thanks to Switchbladd), with PlayStation button names on screen and in settings.
- **Directional sound in the mod's own player:** `game_sound=0` keeps the mod's output, with added playback from nearby world radios.

**PlayStation button names:** with a DualSense, DualSense Edge or DualShock 4, the controls box shows
Cross / Circle / Square / Triangle and L1 / R1 / L2 / R2 automatically. To always show them (for example
with DSX or DS4Windows), open `radio.ini`, change `button_names=auto` to `button_names=playstation`, and
restart the game. `button_names=xbox` always shows Xbox names.

**Updating to 1.3.0:** Replace `gta6-custom-radio.asi`. Copy `custom-index.lsix` and `dj-index.lsix`
to `plugins\gta6-custom-radio\` next to `radio.ini`. Keep your settings, music and YouTube links.
Use `game_sound=0` for direct playback with the Spotify web player.

See `README.txt` in the zip for setup, settings and known limitations.

### New in 1.2.0
- **YouTube and YouTube Music:** put playlist, album or video links in `youtube.txt`; each becomes a
  music source on Custom, with song info, progress bar, scrubbing, next / previous and shuffle.
  The tools it needs (yt-dlp, deno, ffmpeg) are downloaded on first use; songs are cached after they play.
- **Spotify** (desktop app or web player): controlled from the game with all the usual controls,
  song info, progress bar, volume and the fade outside the car. No login or Premium needed.
- **Music sources:** switch between Local Music, Spotify and your YouTube links with **X** on the
  radio wheel; Custom remembers the last one.
- **Controls box:** the controller buttons in the bottom-left corner while the radio wheel is open.
- Overlay text in a cleaner font, sized to your screen.

If Spotify isn't picked up, see Troubleshooting in `README.txt` (Windows' NPSMSvc service).
YouTube playback uses yt-dlp, which YouTube's terms of service don't allow; use it at your own risk.

### 1.1.2 (hotfix)
- The progress and volume bars are now drawn inside the game through VISE's overlay, so they show up
  in recordings and clips. Needs `enable_overlay = true` in `vise.ini`; without it they fall back to
  the old see-through window.
- LT / RT button prompts at the ends of the progress bar.
- Other plugins that draw with VISE's overlay (like `speedometer.asi`) and `.luau` scripts keep working.

### 1.1.1 (hotfix)
- Fixed: Custom stopped when you got out of the car with the engine still running. It now stays on
  and fades with distance, like the game's radio. Fixes issue #1 (song keeps playing after leaving the
  car with the engine on), reported by gcardoso93.

### New in 1.1.0
- **Song title and artist** on the radio wheel, from your files' tags (thanks to gcardoso93).
- **Progress bar** under the song info while the wheel is open, with your place in the song and its length.
- **Scrubbing:** hold D-pad Left, then RT / LT (half press = 1 s steps, full press = 5 s).
- **Volume on the radio wheel:** Y / B with the wheel open, for Custom and for the game's stations
  (separate from the Media volume setting), with a volume bar that fades out.
- Getting out of the car: the music now stays on and fades with distance, like the game's radio.
- Custom stays silent while the car radio is turned off.
- Fixed a crash after loading a save (thanks to gcardoso93).

The progress and volume bars need `enable_overlay = true` in `vise.ini` to appear in recordings.

**Install:** unzip, then copy the `plugins` folder into the folder that holds your runner `.exe`
(for Larp that's `Larp\bin\`). Full instructions and every setting are in `README.txt`.

Built on [GTA6-FM](https://github.com/mastersword64/GTA6-FM) by mastersword64. Runs on [VISE](https://github.com/letilav0/VISE).

</details>
