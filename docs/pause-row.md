# Custom Radio Settings

Use **Pause → Custom Radio Settings** directly below **Settings**. No shortcut opens it during gameplay. The game owns the Settings
screen, focus, layout, animations, Back, scrolling and device prompts.
The ordinary Settings row still leads to the game's preferences.

If another settings provider owns the same screen, the radio leaves it alone.
With only a label conflict it can still use the native page. When the page
itself is occupied, **pause the game and click Custom Radio Settings at
the lower left**. This compatibility panel uses Windows controls and the
same radio settings, files and save rules. Use the list, +/−, Select and
Back. A mouse is recommended; this panel does not replace the game's
controller navigation. Resume the game to dismiss it. If an overlay is
not visible in exclusive fullscreen, try borderless mode.

## Controls

* The six tabs contain 51 radio settings. The permanent Editor section is gone.
  Numeric settings use the game's meters. Left/right or drag adjusts the value.
  Select a number for exact entry. Music boost, Spotify boost and Target
  loudness show the real dB or LUFS value beside the name. The number on
  the right is the bar position (0–100), not the gain: 0 dB is 40% and
  +6 dB is 60%. Target loudness runs from -20 to -10 LUFS (-12 is 80%).
  Now Playing duration (0.5–10 s) uses milliseconds on the
  meter and seconds for exact entry. The cache slider covers 0–16 GiB in
  256 MiB steps and expands for larger saved values. Select it for presets or
  an exact size up to 1,000,000 MiB. A disk space warning appears above 16 GiB.
* **Station name**: type a new name or use **Paste name**, then press Enter
  or choose Save. Backspace deletes a character; hold to repeat. Esc discards the draft. Reopen the wheel to see the change.
  The plugin includes the CUSTOM artwork. Your own `logo.png` still takes priority.
  The logo filename is INI-only: set `custom_logo` in `radio.ini` and restart.
  Blank selects a game icon instead. The default `station_icon=-1` uses the hidden station slot.
* Select a number for precise entry. Other text and color drafts support
  typing, paste and individual characters. Save commits; Back discards.
* **Controls → Controller - Radio wheel**: open the radio wheel or speaker screen on Custom. By default, tap D-pad
  Up for the next song or Down for the previous one. The button that opens
  the wheel is not part of either binding. These work with wheel volume off.
  **Volume step** sets a wheel increment of 1 to 10 percentage points (default five).
  Custom and built-in volume levels save separately.
  On the open wheel use **R2/RT** to fast-forward or **L2/LT** to rewind.
  A light press moves one second; full presses use **Seek step** (default
  five seconds, range 1 to 20). Hold to repeat. A trigger already down while driving must
  be released first. Live streams cannot be rewound.
* **Controls → Keyboard shortcuts** includes every keyboard binding. Only
  seeking requires the Custom radio wheel or speaker screen. Hold **U** to rewind or
  **O** to seek forward in one-second steps. Existing bindings, including
  blank ones, are preserved. External players must support seeking.
* **Advanced** groups Audio, Playback, YouTube, Spotify and Controller - Anytime.
  Anytime Play / pause, Next song and Previous song start unassigned to avoid
  the game’s R1/RB station switch. The keyboard toggle also starts unassigned:
  use the wheel to select Custom. LarpCity uses F8 for vehicle camera auto-centering.
  **Spotify → Player**: the desktop app can route music through game audio.
  The web player plays directly through your browser, without in-game
  direction or muffling. Automatic prefers the desktop app.
  **Appearance → Controller icons** selects PlayStation or Xbox prompts; Automatic
  follows the controller you pressed last.
* To rebind, select **Change key** or **Change button**, release the controls,
  then press the key or button combination. Review it and choose **Save**,
  **Try again** or **Cancel**. **Unassign** asks for confirmation.
* **Controls → Preset → Controls preset** (top of the tab) picks Custom,
  Automatic, Xbox, DualSense or Keyboard. Restart the game after choosing one;
  the menu says so when it saves. Under a preset the shortcut rows show its
  bindings greyed out; choose Custom to change them. **Restore all** on Controls
  sets the preset back to Custom first. See
  [Controls presets](../SETTINGS.md#controls-presets).
* **Controller - Radio wheel** also has the held actions: **Next source (hold)**,
  **Previous source (hold)**, **Play / pause (hold)** and their hold times
  (0 to 10 seconds in half-second steps; select for an exact time, 0 acts on press).
* **Sources → Local Files** lists local tracks and includes Open Music Folder.
  **Sources → YouTube Links** lists URLs and includes Add copied YouTube link.
  Both have Refresh. Each entry has a details page; failed links can be retried.
  Long lists use scrollable groups of 128. The help panel shows the path or URL
  so you can distinguish identical names. A separate confirmation is required
  for removal. A local track moves to removed-music, never permanent deletion;
  removing a URL does not delete cached audio. Back navigates one level.
* The native footer's **Restore default** applies to the focused radio setting
  and **Restore all** only to the current tab. Each is dimmed when there is no
  change to undo. Neither affects other tabs, game preferences, INI-only
  options, tracks or links. Both resets take effect without confirmation.
  Music and link removals still require confirmation.
  Reset all uses the existing per-field conflict checks; if a write fails, it
  stops and reports the error rather than overwriting a concurrent edit.

* **Appearance → Show controls** shows shortcuts for the car wheel and supported
  speaker menus, even when the song progress bar is off. Keyboard, Xbox and
  PlayStation icons fade and slide in and out. Now Playing moves
  above the shortcuts while both are visible.

## Implementation and troubleshooting

On VISE 0.5.0 the mod checks for the `pause_menu` capability and registers
one row on the first game script tick, not during plugin initialization.
Registering earlier can crash VISE during loading. VISE handles the sidebar;
the game draws the Settings widgets. Selecting the row opens the radio tabs.
Moving the highlight alone never opens the page. Back returns to the radio
row using the game's saved selection, not a second highlight.

VISE 0.4.0 uses the existing shared input handler. Both paths keep the game
in charge of pause and resume. If the host rejects the new row or another
provider owns the screen, use the pause-only compatibility panel above.

Native UI callbacks exchange snapshots and ordered events with the radio
tick; only the tick accesses settings, library actions and live audio.
The existing radio.ini save path checks for conflicting changes. There is
no second profile. The root model keeps stable row IDs. An optional trailing
page replaces the active tab's contents on the UI thread. A page generation
rejects stale commands and a file confirmation holds the selected file action.
Only the radio model handles radio actions, back in a subpage and reset prompts. Native labels are private to this adapter.

Check radio.log for the native radio prefix. Registration, live row creation,
routing and screen population are separate events. If the row is absent,
the last of these messages identifies the stage reached. An offline match
does not prove the live UI rendered the row.

## Build and checks

Use x64 MSVC, CMake, the VISE SDK and Rust with the x86_64-pc-windows-msvc
target. Cargo must be on PATH. The static UI component, license and dated source changes are
under `third_party/radio-native`. Keep the corresponding source available
and include the license with the build. The game and its resources are not part of the build.

    cargo test --locked --release --manifest-path third_party/radio-native/Cargo.toml
    cmake --build build --config Release --target gta6-custom-radio gta6cr_menu_integration
    build/Release/gta6cr_menu_integration.exe --check-native

The offline tests exercise the provider and event bridge, simulated app
request, widget callbacks and pause ownership. Verify sidebar visibility,
stock Settings isolation, focus return, controller navigation, text entry
and scrolling in the actual game separately.
