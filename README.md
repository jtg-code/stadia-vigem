# Stadia-ViGEm

Xbox 360 controller emulation for Stadia controller. Supports controllers connected via USB & bluetooth. Supports multiple devices and vibration (wired only). Forked from Mi-ViGEm (https://github.com/grayver/Mi-ViGEm) by grayver.
Xbox 360 controller emulation driver is provided by ViGEm (https://github.com/ViGEm/ViGEmBus), by Benjamin Höglinger.

## Requirements
- Windows 11 (should work on Windows 7-10 also)
- ViGEm bus installed (can be downloaded [here](https://github.com/ViGEm/ViGEmBus/releases))

## How it works
Stadia-ViGEm program at start scans for Stadia Controllers and then proxies found Stadia Controllers to virtual Xbox 360 gamepads (with help from ViGEmBus). Also Stadia-ViGEm subscribes to system device plug/unplug notifications and rescans for devices on each notification.
All found devices are displayed in the tray icon context menu. Manual device rescan can be initiated via the tray icon context menu.

## Double input
Stadia-ViGEm creates a virtual Xbox 360 controller which results in double input issues when some applications will read input from both the virtual and the real Stadia controller. To avoid this, install [HidHide](https://github.com/ViGEm/HidHide) and configure it as follows:
 - Open HidHide Configuration Client
 - On Applications tab:
   - Click "+" button
   - Browse to the Stadia-ViGEm executable you normally use (Stadia-ViGEm-x86.exe or Stadia-ViGEm-x64.exe)
 - On Devices tab:
   - Tick box next to the Stadia controller entry (wired controllers are named "Google LLC Stadia Controller rev. A" & bluetooth controllers are named "HID-compliant game controller")
   - Tick "Enable device hiding" at the bottom of the window
 - Reboot your PC

After this, only Stadia-ViGEm will be able to see the real controller. Note: This means that whenever Stadia-ViGEm isn't running, the controller will not be able to control anything on your PC.

## Settings window
Tray icon -> "Einstellungen..." opens the settings window (the interface language is German). Changes are saved immediately. It has two tabs and a fixed notice about Easy Anti-Cheat at the bottom.

**Tasten tab (Assist and Capture):** The Stadia Assist and Capture buttons have no Xbox 360 counterpart. Bind each of them to a keyboard combination (e.g. `Ctrl+Shift+F13`). Use "Aufnehmen" (hotkey recorder: press the combination, Esc cancels, 10 s timeout) or choose modifiers and key manually, "Leeren" clears the binding. The combination is sent while the button is held and released with it. Keys held when a controller disconnects or the settings change are released.

**Makros tab:** A list of macros; the checkbox switches a macro on or off.
- **Trigger (Ausloeser):** Any Stadia button can be chosen, including Assist and Capture. While a macro is enabled on a button, that button is not passed on to the virtual pad.
- **Type:** "Controller-Makro" (steps on the virtual Xbox 360 pad) or "Tastenkombination" (a keyboard combination that follows the trigger button).
- **Mode:** "einmal" runs to the end once (releasing the trigger does not abort); "wiederholen" restarts as long as the trigger is held. At most one macro runs per controller.
- **Step editor:** Text, one step per line: `<delay_ms> <channel>=<value> ...`, finished by `<delay_ms> END`. Buttons are `A B X Y LB RB LS RS START BACK GUIDE UP DOWN LEFT RIGHT` (0 or 1), triggers `LT RT` (0..255), sticks `LX LY RX RY` (-100..100 percent). Channels a macro sets belong to it while it runs; everything else is passed through from the player. "Pruefen" validates the text.
- **Recording:** "Aufnehmen" records the controller inputs (the first controller that moves) into steps, up to 30 s.
- **Templates:** "Vorlagen hinzufuegen" adds ready-made Rocket League macros: Speedflip left/right, Fast Aerial, Half Flip (Air Roll left = L2, Air Roll right = R1, otherwise the standard Rocket League Xbox layout). Templates are added disabled and without a trigger.

**Randomizer ("Zufall"):** Every macro has a small adjustable random variation of the waits between steps, 0..10 ms (templates: 2 ms). It only varies the timing; values and order of the steps never change.

## Configuration file
Settings are stored in `%APPDATA%\Stadia-ViGEm\settings.ini` (UTF-8, INI-like, `version=1`). The directory can be redirected with the environment variable `STADIA_VIGEM_CONFIG_DIR`. The file is written atomically. A file that cannot be read is renamed to `settings.ini.bad-<date>-<time>` and defaults are used; a file with a newer `version` is read but never overwritten.

## Command line
- `--settings`: open the settings window at start.
- `--no-devices`: do not open any controller (e.g. to run a development build next to an installed instance).
- `--debug-reports`: open a console and print bytes 1-3 of every changed input report in hex (to check the Assist/Capture bits).

## Important notes
- **Easy Anti-Cheat / terms of use:** Rocket League uses Easy Anti-Cheat. Macros and automated input may violate the terms of use of Psyonix/Epic depending on the game mode. The program only shows a notice; use it at your own risk.
- **Template timings are unverified.** They are starting values taken from bot and trainer sources (tick-exact at 120 Hz) and run asynchronously here, so fine-tune the delays on your own setup (step editor).
- **Assist/Capture over Bluetooth is unverified.** The bit layout (byte 2, bit 0 = Capture, bit 1 = Assist) is documented for USB; whether Bluetooth reports the same layout is not confirmed. Check with `--debug-reports` (see `docs/hardware-checklist.md`).
- **HidHide:** A new executable path (e.g. a freshly built version) must be added to the HidHide application list, otherwise it cannot see the controller.

## Build and test
Requires Visual Studio with the C++ tools (MSVC) and the ViGEmClient submodule (`git submodule update --init`).
- `tools\dev.cmd x64 RELEASE test` builds and runs all unit tests (also `x86`, `DEBUG`); without `test` it only builds. Exit code 0 = success.
- `Build.ps1 -RunTests` does the same inside an initialised MSVC environment. If PowerShell refuses to run the script: `powershell -ExecutionPolicy Bypass -File .\Build.ps1 ...`. Use `-SkipBuildToolsSetup 1` to avoid installing PowerShell modules.
- `tools\dev.cmd x64 RELEASE e2e` (`Build.ps1 -E2E`) runs an end-to-end test without Stadia hardware: settings file -> macro runtime -> virtual Xbox 360 pad (ViGEmBus) -> read back with XInput, checking order, values and timing of the templates and that the trigger is suppressed. It needs ViGEmBus, creates one virtual pad and reports `SKIPPED` (not a failure) when ViGEmBus is missing or a game seems to be running. It is not part of `-RunTests` and not run in CI. The E2E test measures timing and can occasionally fail under CPU load (parallel builds, videos); let it run.

## Macro template sources
Only numbers (timings, button assignments) were taken from the following sources, no code was copied. The licenses of the sources have not been checked conclusively (SpeedFlipTrainer is GPL-3.0); this is not legal advice.
- Speedflip: https://github.com/tynidev/SpeedFlipTrainer (GPL-3.0)
- Jump physics: https://github.com/RLBot/RLBot/wiki/Jumping-Physics
- Fast Aerial: https://github.com/VirxEC/VirxERLU
- Half Flip: https://github.com/ViliamVadocz/Otter, https://github.com/atalantus/IAmHuman, https://github.com/Darxeal/BotimusPrime
- Assist/Capture bits: https://github.com/libsdl-org/SDL (`SDL_hidapi_stadia.c`), https://developer.chrome.com/blog/talking-to-the-stadia-controller-with-webhid

## Thanks to

grayver, the developer of Mi-ViGEm that makes up 95% of this program.

This project is inspired by following projects written on C#:
- https://github.com/irungentoo/Xiaomi_gamepad
- https://github.com/dancol90/mi-360

Thanks to following libraries and resources:
- https://github.com/libusb/hidapi for HID implementation
- https://github.com/zserge/tray for lightweight tray app implementation
- https://www.flaticon.com/authors/freepik for application icon
