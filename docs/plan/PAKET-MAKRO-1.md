# PAKET-MAKRO-1: Einstellungs-UI, Assist/Capture-Tastenkombis, Makro-Bereich mit Rocket-League-Vorlagen

Plan-Version 1, 2026-12-20. Ziel-Branch `feature/ui-settings`. Pakete `SV-MAKRO-1` bis `SV-MAKRO-8`.

## Nutzerentscheidungen (verbindlich, 2026-12-20)

- **UI:** Natives Win32-Fenster in reinem C, wird über das Tray-Menü geöffnet, keine neuen Abhängigkeiten (nur Windows SDK).
- **Anti-Cheat/ToS (Easy Anti-Cheat):** Nur ein sichtbarer Hinweis in der UI. Keine Bindung an das Spielfenster, keine Erkennung des Spiels, keine Zusatzlogik.
- **Git:** Feature-Branch `feature/ui-settings`, den SV-MAKRO-1 anlegt. Commit nach jedem abgeschlossenen Paket mit grünen gezielten Tests. Push nach jedem Paket zu `origin` ist ausdrücklich freigegeben. Kein Merge nach `master`.
- **Assist/Capture:** Beide Tasten lösen Tastatur-Kombis per `SendInput` aus. Die Kombi wird in der UI aufgenommen (Hotkey-Recorder).
- **Makro-Bereich:** Mehrere Makros anlegen, einstellen, aufnehmen und einzeln an- und ausschalten. Die Auslöser-Taste ist pro Makro wählbar (Controller-Taste).
- **Vorlagen:** Speedflip links, Speedflip rechts, Fast Aerial, Half Flip. Air Roll links = L2 (LT), Air Roll rechts = R1 (RB), alles andere ist die Standard-Belegung von Rocket League.
- **Nachtrag Zufallsabweichung (Jitter):** Jedes Makro, auch jede Vorlage, hat ein einstellbares Feld `jitter_ms` (± N ms).
  - Variiert werden nur die Wartezeiten zwischen den Schritten, nie Tasten-, Stick- oder Triggerwerte.
  - Hartes Maximum ±10 ms in Code und UI, 0 = aus, Vorlagen-Standard 2 ms.
  - Die Abweichung darf weder die Reihenfolge der Schritte umdrehen noch eine Wartezeit unter 0 bzw. unter das Mindestmaß drücken (Clamp).
  - Zufall kommt aus einem eigenen kleinen PRNG mit eigenem Seed, für Tests injizierbar.
  - Das Feld wird im Makro-Format persistiert, versioniert und hat einen Default.
  - Der Jitter ist eine schlichte Timing-Variation und wird nicht als Umgehung von Anti-Cheat beschrieben oder darauf ausgelegt. Der EAC/ToS-Hinweis bleibt unverändert.

## Blocker (aus dem Trockenlauf)

| Nr | Blocker | Wirkung | Lösung |
|---|---|---|---|
| B1 | Das ViGEmClient-Submodul ist nicht ausgecheckt (`git submodule status` → `-e86924356d…`, Ordner `ViGEmClient/` leer). | Jeder Bau von `stadia-vigem-*.exe` im Repo scheitert (Build.ps1:113 braucht `ViGEmClient/src/*.cpp` und `ViGEmClient/include`). | SV-MAKRO-1, Schritt 1: `git submodule update --init` (nur lokal, ändert keinen Commit). In einer Wegwerfkopie geprüft: Der gepinnte Stand e869243 lässt sich klonen und baut grün. |
| B2 | Hardware-Prüfung mit dem echten Stadia-Controller ist blockiert. HidHide verbirgt das Gerät vor Prozessen, die nicht auf der Whitelist stehen (Öffnen mit Zugriff 0 → `ERROR_ACCESS_DENIED` (5)). Zusätzlich hält die installierte Instanz `%USERPROFILE%\stadia-vigem-x86.exe` den Controller. | Nur die Hardware-Abnahmen sind betroffen (Assist/Capture über Bluetooth, Vorlagen im Spiel). Die Implementierung ist nicht blockiert. | Entscheidungspunkt E7: Der Nutzer beendet die Instanz und nimmt den Dev-Exe-Pfad in HidHide auf. Bis dahin gilt die Verifikation ohne Hardware (Unit-Tests, E2E über ViGEm/XInput, UI-Automation). |

Kein Blocker, aber offen (gelb): Das Bluetooth-Layout von Assist/Capture ist unbelegt (siehe Analyse). Die CI läuft auf dem Feature-Branch nicht (siehe E5). Das lokale Modell war nicht verfügbar.

## Verständnis

Die Tray-App bildet heute jeden Stadia-Controller auf ein virtuelles X360-Pad ab. Hinzu kommen:

1. ein Einstellungsfenster, das über das Tray-Menü geöffnet wird;
2. die Abbildung von Assist und Capture auf frei aufnehmbare Tastatur-Kombis, gehalten gespiegelt (Druck → key down, Loslassen → key up);
3. ein Makro-Bereich: Liste mit An/Aus, Editor, Aufnahme. Ein Makro überlagert auf Knopfdruck einer wählbaren Controller-Taste den X360-Report zeitgesteuert, mit einstellbarem Jitter;
4. vier Rocket-League-Vorlagen. Ihre Timings stammen aus Bot- und Trainer-Quellen (Tick-genau, 120 Hz). Sie sind als unverifizierte Startwerte markiert, die am eigenen Setup feinjustiert werden.

Erfolg heißt:

- alle Unit-Tests sind grün, die x86- und x64-Bauten sind grün;
- der E2E-Lauf über ViGEm/XInput hält die Timing-Toleranz ein;
- die UI ist per UI-Automation nachweisbar;
- die Hardware-Checkliste für den Nutzer liegt vor.

## Analyse mit Belegen

**Datenfluss heute**
- **Einlesen:** Ein Input-Thread je Controller (`libstadia/src/stadia.c:153`, `_stadia_input_thread` 38-95) liest Reports mit 10 ms Timeout (stadia.c:16, 45). Er prüft den Header `0x03` (54) und parst nach `controller->state` unter `state_lock` (59-87). Danach ruft er `stadia_update_callback` auf (89).
- **Weitergabe:** `stadia_controller_update_cb` (`stadia-vigem/src/main.c:283-328`) sucht das Gerät unter dem Shared-Lock `active_devices_lock` (286-295). Es bildet Tasten, Trigger und Sticks auf `XUSB_REPORT` ab (304-325) und sendet mit `vigem_target_x360_update` (326).
- **Report-Länge:** Der Puffer ist `caps.InputReportByteLength` groß (`libstadia/src/hid.c:298`). Es gibt keine Längenprüfung vor dem Zugriff auf Byte 1-9 (stadia.c:63-85).

**Assist/Capture**
- **Nicht geparst:** Von Byte 2 werden nur Bit 7-4 ausgewertet (stadia.c:65-68: RS, Options, Menu, Stadia). Es gibt keine Konstanten (`libstadia/include/stadia.h:21-36`, höchste ist `0x00004000`). Das Parsing muss erweitert werden.
- **Belegung über USB/WebHID:** Byte 2 Bit 0 = Capture (`0x01`), Bit 1 = Assistant (`0x02`). Quellen:
  - SDL `SDL_hidapi_stadia.c` (`data[2] & 0x01` → STADIA_CAPTURE, `& 0x02` → GOOGLE_ASSISTANT, plus `size < 10 || data[0] != 0x03` verwerfen);
  - Chrome-WebHID-Artikel (Report-ID 3, zweites Datenbyte 1 = Capture, 2 = Assistant);
  - Unity-Layout-Gist (Offset 2, Bit 0/1).
- **Bluetooth:** Der Controller ist hier per **Bluetooth LE** verbunden (PnP: „HID-konformer Gamecontroller“, VID&0218D1_PID&9400). Ob BT dasselbe Layout liefert, ist unbelegt (HidHide verweigert den Zugriff). Das wird eine Messaufgabe (`--debug-reports`, Hardware-Checkliste H1).

**Tray und Message-Loop**
- **Fenster und Loop:** Ein verstecktes Fenster (`stadia-vigem/src/tray.c:156`). `tray_loop` macht `GetMessage`/`DispatchMessage` ohne `IsDialogMessage` (175-193). In einem Einstellungsfenster würde Tab-Navigation deshalb ohne Erweiterung nicht funktionieren.
- **Menü:** Läuft über `TrackPopupMenu` → `WM_COMMAND` → Callback (42-71). Das Menü-Array hat die feste Größe 5 (main.c:76) und muss für „Einstellungen…“ auf 6 wachsen. Die Hauptschleife steht in main.c:397-400.
- **Libs:** Werden per `#pragma comment(lib, …)` eingebunden (tray.c:12-13, hid.c:17-20, stadia.c:14). Neue Libs wie comctl32 folgen diesem Muster, deshalb ist dafür keine Lib-Änderung in Build.ps1 nötig.
- **Konsole:** main.c:17-19 setzt `/SUBSYSTEM:windows`, solange `_DEBUG` fehlt. Build.ps1 definiert `_DEBUG` auch im DEBUG-Bau nicht (Build.ps1:8-9), `printf` ist also unsichtbar. `--debug-reports` braucht daher `AllocConsole`.
- **Einzelinstanz:** `CreateMutex` ohne Prüfung auf `ERROR_ALREADY_EXISTS` (tray.c:140) verhindert keine zweite Instanz. Ein Dev-Build parallel zur installierten Instanz ist möglich, darf aber keine Geräte öffnen (`--no-devices`).
- **Manifest:** `res.rc` enthält nur Icon und Versionsinfo, kein Manifest (`stadia-vigem/res/res.rc:3-27`). Ohne Manifest gibt es keine Common Controls v6 und keine DPI-Angabe.

**Bau und CI**
- **Flags:** `/W4 /D_UNICODE /DUNICODE` (Build.ps1:8). Der Exe-Bau globbt `stadia-vigem/src/*.c` (113). Der Tester wird nur für x86 gebaut (143 auskommentiert).
- **Kein Fehler-Gate:** Kein einziges `$LASTEXITCODE` wird geprüft (64-65, 88, 112-113). Ein gescheiterter früher Schritt kann unbemerkt bleiben.
- **Workflow:** Läuft nur bei Push/PR auf `master` und bei `workflow_dispatch` (`.github/workflows/main.yml:7,9,12`). Aufruf ist `.\Build.ps1 RELEASE x64 $True` (36), Checkout mit `submodules: recursive` (26).

**Nebenläufigkeit (relevant, weil der Makro-Timer zum zweiten Schreiber wird)**
- **Race in `update_cb`:** Der Shared-Lock wird freigegeben (main.c:295), danach wird `active_device` benutzt (302-326). Das ist ein Use-after-free-Risiko gegen `remove_device` (173-211). SV-MAKRO-5 hält den Lock künftig über die Weitergabe.
- **ViGEm-Update:** `vigem_target_x360_update` nutzt pro Aufruf ein eigenes `OVERLAPPED` mit Event (ViGEmClient.cpp:806-826, Stand e869243). Aufrufe aus zwei Threads sind möglich. Die Reihenfolge der Reports braucht aber einen eigenen Lock pro Gerät.
- **Vorbestehend, nicht im Umfang (Folgepunkte F1-F5):**
  - F1: `refresh_devices` hält den Shared-Lock und ruft `stadia_controller_destroy` → `remove_device` (exklusiv) auf. SRW-Locks sind nicht rekursiv, es droht ein Selbst-Deadlock (main.c:221-245, stadia.c:212, main.c:177).
  - F2: `stadia_controller_destroy` wartet auf ein nicht initialisiertes Handle-Array (stadia.c:189-192).
  - F3: Vorrangfehler `!x <= 0` (stadia.c:128).
  - F4: Mutex ohne Prüfung (tray.c:140).
  - F5: Callback-Variablen sind im Header definiert (stadia.h:71-72; funktioniert mit MSVC als tentative definition).

## Vorbedingungen (Trockenlauf am 2026-12-20)

| Prüfung | Status | Beleg |
|---|---|---|
| Lokales Modell (`mcp__lokal__*`) | rot | `lokal_status`: FreeToken-Engine aus, Aufruf → sofortiger Fehler, normal weitergearbeitet |
| Arbeitsbaum, Sperren | grün | `master`, `git status` sauber, keine `.git/*.lock` |
| Remote, Push-Recht | grün | `ssh -T git@github.com` → authentifiziert; `gh api repos/<owner>/stadia-vigem` → `push: true`, öffentlich, Fork von `walkco/stadia-vigem`; `feature/ui-settings` existiert remote nicht |
| SSH-Schlüssel | grün | ED25519 vorhanden, Fingerabdruck `SHA256:HT9f2pSb…` (nur Existenz und Fingerabdruck geprüft) |
| ViGEmClient-Submodul | **rot (B1)** | siehe Blocker |
| Toolchain | grün | VS 2026 Community und Professional 18.9; MSVC 14.51.36231 (dazu 14.44, 14.38); `vcvarsall.bat` vorhanden; nach vcvarsall liegen `cl.exe`, `lib.exe`, `rc.exe` (SDK 10.0.26100) im PATH |
| SDK-Bibliotheken | grün | ComCtl32.Lib, User32.Lib, shell32.lib, Uxtheme.lib, WinMM.Lib, hid.lib, SetupAPI.Lib (SDK 10.0.26100, x64) |
| Baseline-Bau | grün | Wegwerfkopie (git archive plus geklontes Submodul) im Scratchpad: x64 RELEASE und x86 RELEASE → Exit 0, alle Exe/Lib erzeugt; 14 vorbestehende Warnungen (hid.c:126/292/417, stadia.c:107, main.c:85/278/332/340/341, tray.c:61/207/264/265, ViGEm Common.h:253) |
| Aufruf Build.ps1 lokal | gelb | `powershell -File .\Build.ps1 RELEASE x64 $True` scheitert (String → Bool). Es funktioniert: `-Command "& .\Build.ps1 -Configuration RELEASE -Architecture x64 -SkipBuildToolsSetup 1"` nach vcvarsall. **Ohne** `-SkipBuildToolsSetup` installiert bzw. aktualisiert Build.ps1:18-32 die PS-Module VSSetup und WintellectPowerShell aus der PSGallery; beide sind nicht installiert, also immer mit Skip arbeiten |
| Gate-Stärke Build.ps1 | gelb | keine Exit-Code-Prüfung (s. Analyse), Behebung in SV-MAKRO-1 |
| pwsh | gelb | lokal nicht installiert (Windows PowerShell 5.1); die CI nutzt pwsh |
| API-Probe | grün | Wegwerfprogramm mit `/W4 /WX`: `InitCommonControlsEx` (Tab/ListView/Hotkey/UpDown/Bar), `SendInput`, `SetWindowsHookExW(WH_KEYBOARD_LL)`, `HOTKEY_CLASSW`, `LVS_EX_CHECKBOXES`, `CreateWaitableTimerExW(…HIGH_RESOLUTION…)` kompilieren und linken |
| Timer-Genauigkeit | grün | gemessen (Überschuss über dem Soll): `Sleep(1)` p50 +14,4 ms; `Sleep(8)` p50 +7,4 ms; Waitable normal 8 ms p50 +7,5 ms; **Waitable HIGH_RESOLUTION** 1 ms p50 +0,52/p99 +1,0 ms, 8 ms p50 +0,25/p99 +0,94 ms, 25 ms p50 +0,30/max +3,98 ms |
| Bereits rote Tests | – | Es gibt keine Test-Suite. `stadia-tester/src/main.c` ist nur ein RawInput-Lister |
| CI | gelb | Trigger nur `master` (main.yml:7,9) plus `workflow_dispatch`; `gh run list` auf dem Fork leer (nie gelaufen); `actions/checkout@v2`, `ilammy/msvc-dev-cmd@v1` sind alt |
| ViGEmBus, HidHide | grün | Dienste `ViGEmBus` und `HidHide` laufen (RUNNING) |
| Stadia-Controller | vorhanden, **nicht zugreifbar (B2)** | per Bluetooth LE verbunden; HID-Öffnen → Fehler 5 (HidHide); installierte Instanz läuft |

## Ansätze und Abwägung (Empfehlung jeweils zuerst)

**1. Makro-Engine: Wie überlagern Makros den X360-Report?**

Die Engine überlagert den Report über eine reine Engine plus einen einzigen Timer-Thread mit hochauflösendem Waitable-Timer. Gerechnet wird mit absoluten Deadlines auf QPC-Basis.

- **Ausführung:** Die Engine (`core/macro_engine.c`) ist ein Zustandsautomat ohne Seiteneffekte. Uhr (µs) und Seed werden injiziert. Der Timer-Thread (`src/macro_runtime.c`) wartet per `WaitForMultipleObjects` auf drei Dinge: den Timer (`CreateWaitableTimerExW`, `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`), ein Wake-Event (neues Makro oder Konfig-Wechsel) und ein Stop-Event. Fällige Schritte werden in Listenreihenfolge angewandt; bei Verspätung wird nachgeholt. Danach wird publiziert.
- **Deadlines:** `deadline_k = deadline_{k-1} + jitter(delay_k)`, also ohne Drift durch späte Wecker. Gemessen p50 ≤ 0,5 ms; das ist weit unter einem Physik-Tick (8,33 ms).
- **Auslöse-Logik:** Auslöser ist die steigende Flanke der Auslöser-Taste. Modus `einmal` (Standard): Das Makro läuft bis END durch, Loslassen bricht nicht ab. Modus `wiederholen`: Nach END startet es neu, solange die Taste gehalten ist. Pro Controller läuft höchstens ein Makro. Ein Auslöser während eines laufenden Makros wird ignoriert.
- **Kanal-Besitz:** Jeder Kanal, den ein Makro in irgendeinem Schritt setzt, gehört ihm während der Laufzeit (Startwert 0 bzw. losgelassen). Alle anderen Kanäle reicht die Engine vom Spieler durch. Nach END kehren alle Kanäle zum Spieler zurück.
- **Durchgereichte Auslöser-Taste:** Sie wird unterdrückt, solange ein aktiviertes Makro auf ihr liegt (E1).
- **Locking:** Die Reihenfolge ist immer `active_devices_lock` → Slot-Lock (SRW, je Gerät) und nie umgekehrt. Der Timer-Thread nimmt nur Slot-Locks. `rt_device_remove(ctx)` läuft unter dem exklusiven `active_devices_lock` vor `free`. Nach der Rückkehr wird für dieses `ctx` nie mehr publiziert.
- **Verworfen:** Ausführung im Input-Callback blockiert entweder das HID-Lesen (Sleep) oder stockt, sobald keine Reports kommen (die Report-Rate ist unbekannt). Dazu kommen `timeBeginPeriod`/`Sleep`, Multimedia-Timer, Busy-Wait und ein Thread pro Gerät; Gründe siehe „Verworfene Ansätze“.

**2. Makro-Format und Persistenz**

Gewählt ist ein eigenes INI-artiges UTF-8-Textformat mit Schritt-DSL. Parser und Serializer sind rein in C (in `core/`, testbar). Das Datei-I/O liegt in einem dünnen Adapter.

- **Ablage:** `%APPDATA%\Stadia-ViGEm\settings.ini`, für Tests per `STADIA_VIGEM_CONFIG_DIR` umlenkbar.
- **Schreiben:** Atomar über eine `.tmp`-Datei und `MoveFileExW(MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)`.
- **Fehlertoleranz:** Unbekannte Schlüssel werden ignoriert. Kaputte Zeilen erzeugen einen Fehler mit Zeilennummer, der Rest wird geladen. Eine unlesbare Datei wird nach `settings.ini.bad-YYYYMMDD-HHMMSS` umbenannt, die App startet mit Defaults und zeigt eine Tray-Warnung.
- **Versionierung:** `version=1`. Ist `version>1`, wird nur gelesen und nie geschrieben (UI-Hinweis).
- **Verworfen:** JSON von Hand (mehr Code, kein Gewinn), `Get/WritePrivateProfileString` (keine doppelten `step=`-Schlüssel, nicht atomar), Registry (nicht sicherbar oder teilbar).

**3. Recorder**

- **Hotkey-Recorder (Tastatur-Kombi):** Ein `WH_KEYBOARD_LL`-Hook ist nur während der Aufnahme aktiv und läuft auf dem UI-Thread, den die Tray-Loop pumpt.
  - Er schluckt die Tasten, damit die Win-Taste nicht das Startmenü öffnet. Die erste Nicht-Modifier-Taste schließt die Aufnahme ab; Esc bricht ab, Timeout nach 10 s.
  - Unhook erfolgt in allen Pfaden (Abschluss, Abbruch, Timeout, `WM_DESTROY`).
  - Zusätzlich gibt es eine manuelle Alternative mit Modifier-Checkboxen und Tasten-Dropdown.
  - Warnungen erscheinen bei `Win+L`; `Strg+Alt+Entf` ist nicht sendbar.
  - Das `HOTKEY_CLASS`-Control ist verworfen: kein Win-Modifier, keine Druck-Taste, damit keine typischen Capture-Kombis wie `Win+Alt+Druck`. `WM_KEYDOWN` im Control ist verworfen: Win öffnet das Startmenü, Druck liefert kein KEYDOWN.
- **Makro-Recorder:**
  - Aufgenommen werden die X360-Kanäle (nach dem Mapping) des ersten Controllers, der nach dem Start eine Eingabeänderung liefert. Zeitstempel kommen vom Report-Eingang (QPC).
  - Die Aufnahme beginnt mit der ersten Änderung und endet mit „Stopp“ in der UI oder nach 30 s.
  - END wird auf die letzte Änderung + 50 ms gesetzt.
  - Rauschfilter: Sticks ±3 % Hysterese mit ±8 % Totzone auf 0, Trigger ±8; Grenze 512 Schritte.
  - Während der Aufnahme ist die Engine dieses Controllers pausiert (reine Durchleitung).
  - Die UI bleibt bedienbar: Der Status wird per `WM_TIMER` alle 100 ms gepollt, der Controller arbeitet unabhängig vom Fokus.

**4. Assist/Capture**

- **Parsing:** `stadia_parse_report()` wird als reine Funktion aus stadia.c herausgelöst. Neu sind die Längenprüfung ≥ 10 sowie `STADIA_BUTTON_ASSIST 0x00008000` (Byte 2 Bit 1) und `STADIA_BUTTON_CAPTURE 0x00010000` (Byte 2 Bit 0).
- **Weitergabe:** Die Engine erkennt Flanken und liefert Key-Events zurück. Der Adapter `keys_send.c` sendet `SendInput`:
  - beim Drücken die Modifier in fester Reihenfolge Ctrl, Shift, Alt, Win (jeweils die linke Variante) und dann die Taste;
  - beim Loslassen in umgekehrter Reihenfolge;
  - `KEYEVENTF_EXTENDEDKEY` für erweiterte VKs.
- **Hängende Tasten:** Beim Entfernen eines Geräts, bei Konfig-Wechsel und beim Beenden gehen Key-Ups für alle gehaltenen Kombis raus.
- **X360:** Assist und Capture werden nicht ans X360-Pad gereicht, dort gibt es keine Entsprechung.

**5. UI-Aufbau und Hosting**

Das Fenster ist ein nicht-modales Top-Level-Fenster auf dem Tray-Thread, programmatisch erzeugt (`CreateWindowEx`). `tray_loop` ruft `IsDialogMessage` für das registrierte Fenster auf (`tray_set_dialog(HWND)`).

- **Tabs:** „Tasten“ (Assist und Capture: aktiv, angezeigte Kombi, Aufnehmen, Leeren, manuelle Wahl) und „Makros“.
- **Makro-Liste:** ListView mit Checkbox = an/aus. Spalten Name, Auslöser, Typ, Modus, Jitter. Knöpfe Neu, Bearbeiten, Duplizieren, Löschen, „Vorlagen hinzufügen“, Aufnehmen.
- **Hinweis:** Unten steht fest der EAC/ToS-Hinweis.
- **Editor:** Modaler Dialog mit Name, Typ (Controller-Makro | Tastenkombination), Auslöser, Modus und Zufallsabweichung (UpDown 0-10 ms). Dazu ein mehrzeiliges Schritt-Edit (DSL) mit „Prüfen“ und „Aufnehmen/Stopp“.
- **Speichern:** Erfolgt sofort beim Übernehmen.
- **Konventionen:** `TCHAR`/`TEXT()` wie im Bestand (UNICODE ist gesetzt). Ein Manifest in res.rc bringt Common Controls v6 und `dpiAware`.
- **Verworfen:**
  - .rc-Dialogvorlagen: eine zentrale res.rc wäre eine geteilte Datei und verhindert Parallelarbeit;
  - modale `DialogBox` aus dem Tray-Callback: verschachtelte Loop im `WM_COMMAND` der Tray-Prozedur, Wiedereintritt;
  - eigener UI-Thread: zweite Loop ohne Nutzen.

**6. Tests**

- **Reine Module** liegen in `stadia-vigem/core/` (keine Threads, kein I/O, keine UI; Zeit und Zufall injiziert). Jede `tests/test_*.c` wird ein eigenes Test-Exe, gelinkt mit `core/*.c` und `bin/libstadia-<arch>.lib`. Es gibt keine geteilte Registrierungsdatei.
- **Framework:** `tests/tinytest.h` (Header-only: `CHECK`, `CHECK_EQ`, Zähler, Exit-Code = Fehlerzahl).
- **Lauf:** `Build.ps1 -RunTests` führt alle Test-Exe aus und bricht mit Exit 1 ab.
- **Engine-Zeitverlauf:** wird mit einer Fake-Uhr getestet.
- **E2E ohne Stadia-Hardware:** Ein virtuelles X360-Pad über ViGEmBus wird per XInput zurückgelesen (SV-MAKRO-8).
- **UI:** Wird per UI-Automation (PowerShell, `UIAutomationClient`) und Screenshot belegt.
- **Gegenproben:** Gezielte Fehler werden in Wegwerfkopien eingebaut und müssen rot werden.
- **Nur mit Hardware prüfbar:** H1-H4 (Checkliste unter SV-MAKRO-8).

## Architektur und Schnittstellen

```
Input-Thread je Controller                         Timer-Thread (genau 1)
stadia_parse_report() → stadia_state (+ASSIST/CAPTURE)   macro_runtime.c: wartet auf HighRes-Timer | Wake | Stop
        │                                                       │
main.c update_cb ── hält active_devices_lock (shared) ──► rt_on_input(ctx, state)      me_tick(now)
                                   └──────────► Slot-Lock je Gerät ◄────────────────┘
                                   macro_engine (core, rein): Flanken, Overlay, Unterdrückung, Jitter
                                        │ pad_state                         │ Key-Events
                         publish(ctx) → main.c → XUSB_REPORT → ViGEm        keys_send.c → SendInput
UI (= Tray-Thread): tray_loop → IsDialogMessage → ui_settings / ui_keys_tab / ui_macros / ui_macro_edit
                    app_api: get_config | apply_config (validate → config_store atomar → rt_apply_config) | rec_*
```

Vertrags-Header (Skizzen; SV-MAKRO-1 legt sie an, danach gelten die Eigentümer aus der Paketliste; Änderungen nur additiv, inkompatible nur über den Koordinator):

```c
/* pad.h (SV-MAKRO-1) */
struct pad_state { WORD buttons; /* XUSB_GAMEPAD_*-Bitwerte */ BYTE lt, rt; SHORT lx, ly, rx, ry; };
void pad_from_stadia(const struct stadia_state *in, DWORD suppress_stadia_mask, struct pad_state *out);

/* macro.h (Eigentümer SV-MAKRO-2) */
enum macro_type { MACRO_CONTROLLER, MACRO_KEYS };  enum macro_mode { MACRO_ONCE, MACRO_REPEAT };
struct key_combo { BYTE mods; /* KC_CTRL|KC_SHIFT|KC_ALT|KC_WIN */ BYTE vk; };
struct macro_step { DWORD delay_ms; DWORD set_mask; /* CH_*-Bits */ struct pad_state v; BOOL end; };
struct macro { WCHAR name[64]; enum macro_type type; BOOL enabled; DWORD trigger; /* genau ein STADIA_BUTTON_* */
               enum macro_mode mode; BYTE jitter_ms; struct key_combo keys; WCHAR template_id[32];
               int step_count; struct macro_step *steps; };
struct key_binding { BOOL enabled; struct key_combo combo; };
struct app_config { int version; BOOL read_only; struct key_binding assist, capture; int macro_count; struct macro *macros; };
struct parse_diag { int line; WCHAR msg[128]; int warnings; };
int  config_parse(const WCHAR *text, size_t len, struct app_config *out, struct parse_diag *d);
int  config_serialize(const struct app_config *c, WCHAR **out_text);          /* free() durch Aufrufer */
int  config_validate(const struct app_config *c, struct parse_diag *d);       /* Grenzen, Auslöser-Konflikte */
int  steps_parse(const WCHAR *text, struct macro *m, struct parse_diag *d);   /* Editor */
int  steps_format(const struct macro *m, WCHAR **out_text);
int  config_clone(const struct app_config *src, struct app_config *dst);  void config_free(struct app_config *c);

/* keys.h (SV-MAKRO-2) */
int  key_combo_parse(const WCHAR *s, struct key_combo *out);   /* "WIN+ALT+SNAPSHOT", "CTRL+0x7C" */
int  key_combo_format(const struct key_combo *k, WCHAR *buf, size_t n, BOOL localized); /* "Strg+Umschalt+F13" */
int  keys_build_inputs(const struct key_combo *k, BOOL down, INPUT *out, int max);     /* rein */

/* macro_engine.h (SV-MAKRO-3) */
#define ME_NO_DEADLINE  INT64_MAX
#define ME_JITTER_MAX_MS 10
struct me_key_event { struct key_combo combo; BOOL down; };
struct macro_engine *me_create(const struct app_config *cfg, UINT32 seed);    /* kopiert cfg */
void  me_destroy(struct macro_engine *e);
void  me_set_config(struct macro_engine *e, const struct app_config *cfg, struct me_key_event *ev, int max, int *n);
INT64 me_on_input(struct macro_engine *e, DWORD stadia_buttons, INT64 now_us, struct me_key_event *ev, int max, int *n);
INT64 me_tick(struct macro_engine *e, INT64 now_us, BOOL *changed);
void  me_compose(const struct macro_engine *e, const struct stadia_state *user, struct pad_state *out);
void  me_set_paused(struct macro_engine *e, BOOL paused);
void  me_release_all(struct macro_engine *e, struct me_key_event *ev, int max, int *n);
DWORD me_jitter_delay(UINT32 *rng, DWORD delay_ms, BYTE jitter_ms);           /* rein, siehe Jitter-Regel */

/* macro_rec.h (SV-MAKRO-3) */
void rec_start(struct macro_rec *r);  void rec_feed(struct macro_rec *r, const struct pad_state *s, INT64 now_us);
int  rec_finish(struct macro_rec *r, struct macro *out);   int rec_status(const struct macro_rec *r, int *steps, DWORD *ms);

/* macro_templates.h (SV-MAKRO-7) */
int macro_templates_count(void);  int macro_templates_get(int i, struct macro *out);   /* deaktiviert, ohne Auslöser */

/* app_api.h (eingefroren nach SV-MAKRO-1; Implementierung: Stub SV-MAKRO-1, echt SV-MAKRO-5) */
struct app_api { int (*get_config)(struct app_config *out); int (*apply_config)(const struct app_config *c, WCHAR *err, size_t n);
                 int (*rec_start)(void); int (*rec_status)(int *steps, DWORD *ms); int (*rec_stop)(struct macro *out);
                 int (*controller_count)(void); };
const struct app_api *app_api_get(void);

/* ui.h / ui_pages.h (SV-MAKRO-4) */
BOOL ui_settings_show(void);   HWND ui_settings_hwnd(void);
HWND ui_keys_page_create(HWND parent, const RECT *rc, const struct app_api *api);
HWND ui_macros_page_create(HWND parent, const RECT *rc, const struct app_api *api);   /* Implementierung SV-MAKRO-6 */

/* runtime.h (SV-MAKRO-5) */
typedef void (*rt_publish_fn)(void *ctx, const struct pad_state *s);
typedef void (*rt_keys_fn)(const struct me_key_event *ev, int n);
int  rt_init(rt_publish_fn pub, rt_keys_fn keys);   void rt_shutdown(void);
void rt_device_add(void *ctx);   void rt_device_remove(void *ctx);   void rt_on_input(void *ctx, const struct stadia_state *s);
int  rt_apply_config(const struct app_config *c);
```

## Makro-Format (Version 1) und Jitter-Regel

```ini
; Stadia-ViGEm Einstellungen (UTF-8)
[general]
version=1
[button.assist]
enabled=1
keys=CTRL+SHIFT+F13
[button.capture]
enabled=1
keys=WIN+ALT+SNAPSHOT
[macro.1]
name=Speedflip links
type=controller          ; controller | keys
enabled=0
trigger=NONE             ; A B X Y LB RB LS RS UP DOWN LEFT RIGHT MENU OPTIONS STADIA ASSIST CAPTURE | NONE
mode=once                ; once | repeat
jitter_ms=2              ; 0..10, fehlt → 0, >10 → 10 + Warnung
template=rl_speedflip_left
step=0 RT=255 B=1
step=490 A=1 LX=100
; ... weitere step=-Zeilen, Reihenfolge = Ausführungsreihenfolge
step=333 END
```

- **Schrittzeile:** `<delay_ms> <Zuweisungen…>` oder `<delay_ms> END`. `delay_ms` (0..60000) ist die Wartezeit relativ zum vorigen Schritt; beim ersten Schritt relativ zur Auslösung. `#` leitet einen Kommentar ein.
- **Kanäle:** `A B X Y LB RB LS RS START BACK GUIDE UP DOWN LEFT RIGHT` = 0/1; `LT RT` = 0..255; `LX LY RX RY` = -100..100 (Prozent, `+LY` = Stick nach vorn).
- **END:** Gibt alle besessenen Kanäle frei und beendet das Makro. Fehlt END, ist das ein Validierungsfehler.
- **Grenzen:** ≤ 64 Makros, ≤ 512 Schritte, Name ≤ 63 Zeichen, Gesamtdauer ≤ 60 s.
- **Konflikte (`config_validate`):** Zwei aktivierte Makros mit demselben Auslöser. Ein Makro auf ASSIST bzw. CAPTURE, während dort eine aktive Tastenbindung liegt.
- **Jitter-Regel (`me_jitter_delay`):**
  - `j = min(jitter_ms, 10, delay_ms / 4)`. Ist `j == 0`, wird `delay_ms` exakt zurückgegeben, ohne den PRNG weiterzuschalten.
  - Sonst `delay_ms - j + (xorshift32(rng) % (2j+1))`. Das liegt in `[delay-j, delay+j]` ⊂ `[0,75·delay; 1,25·delay]`.
  - Delay 0 bleibt 0 (gleichzeitige Schritte bleiben gleichzeitig).
  - Weil die Wartezeiten relativ sind und Deadlines monoton steigen, kann sich die Reihenfolge nie umdrehen.
  - Die Vorlagen nutzen nur Delays 0 oder ≥ 25 ms. Bei 2 ms Jitter bleibt jede Phase ≥ 23 ms, also > 2 Physik-Ticks.
  - Der Seed ist je Engine `QPC ^ Geräteindex`; Tests injizieren ihn.

## Rocket-League-Vorlagen (Startwerte, unverifiziert, am Setup feinjustieren)

Annahme zur Belegung (A1): A = Sprung, B = Boost, RT = Gas, LT = Air Roll links, RB = Air Roll rechts, Stick nach vorn = `+LY`. Die Bot-Werte sind tick-synchron (120 Hz = 8,33 ms/Tick). Das Makro läuft asynchron dazu, deshalb sind Phasen unter 2 Ticks auf 25 ms angehoben. Gleichzeitig gesetzte Werte gehen im selben XUSB-Report raus, sind also atomar. Alle Vorlagen: `mode=once`, `jitter_ms=2`, `enabled=0`, `trigger=NONE` (E2).

**Speedflip links** (`rl_speedflip_left`), übertragen aus `tynidev/SpeedFlipTrainer`, `BotAttempt::Become26Bot` (beforeJump 59, jumpDuration 11, Dodge -26°, cancelSpeed 5, beforeCancelAdjust 59, adjust 0,75 für 16 Ticks, Roll -1 für 40 Ticks):

| # | delay ms | Zuweisungen | Herkunft |
|---|---|---|---|
| 0 | 0 | RT=255 B=1 | Anlauf mit Gas und Boost (Kickoff; für Spielsituationen das nächste Delay auf 0 setzen) |
| 1 | 490 | A=1 LX=100 | erster Sprung, Lenkung voll rechts (59 Ticks Anlauf) |
| 2 | 92 | A=0 | Sprung loslassen (11 Ticks gehalten; Bot: 1 Tick los → hier 25 ms) |
| 3 | 25 | A=1 LX=-44 LY=90 | Dodge diagonal -26° (sin = -0,44, cos = 0,90) |
| 4 | 42 | A=0 LX=0 LY=-100 | Flip-Cancel, Stick voll zurück (5 Ticks nach Dodge; Trainer-Grenze < 13 Ticks) |
| 5 | 492 | LX=-75 LY=-75 | Korrektur unten-links (59 Ticks Cancel) |
| 6 | 133 | LX=0 LY=-100 LT=255 | Air Roll links plus Stick zurück (16 Ticks Korrektur) |
| 7 | 333 | END | 40 Ticks Air Roll; Gesamtdauer 1607 ms |

**Speedflip rechts** (`rl_speedflip_right`): wie links, aber alle `LX` mit umgekehrtem Vorzeichen und `LT=255` ersetzt durch `RB=1`.

**Fast Aerial** (`rl_fast_aerial`). Grundlage: RLBot „Jumping-Physics“ (Sprung halten wirkt maximal 0,2 s, 120 Hz, zweiter Sprung 1,25-1,45 s möglich) und `VirxERLU util/routines.py` (Sprung 0,2 s halten, 2 Ticks los, im 3. Tick zweiter Sprung, Stick dabei neutral, damit kein Dodge entsteht):

| # | delay ms | Zuweisungen | Herkunft |
|---|---|---|---|
| 0 | 0 | A=1 B=1 LY=-100 | erster Sprung, Boost, Nase hoch |
| 1 | 200 | A=0 LY=0 | maximale Haltezeit erreicht; Stick neutral, damit der 2. Sprung ein Doppelsprung wird |
| 2 | 25 | A=1 | zweiter Sprung |
| 3 | 50 | A=0 LY=-100 | Nase wieder hoch |
| 4 | 250 | END | Übergabe an Spieler (Boost und Stick wieder frei); Gesamtdauer 525 ms |

**Half Flip** (`rl_half_flip`). Grundlage: `ViliamVadocz/Otter src/move/half_flip.py` (0,05/0,05/0,2/0,2/0,5 s), `atalantus/IAmHuman states/half_flip.py` (Sprung 0-0,1 s, los bis 0,15 s, Dodge zurück bis 0,35 s, Cancel ab 0,4 s, Roll und Boost 0,575-1,2 s), `Darxeal/BotimusPrime half_flip.py` (Sprung 0,12 s, Boost ab 0,4 s). Rückwärtsfahrt kommt vom Spieler (wird durchgereicht):

| # | delay ms | Zuweisungen | Herkunft |
|---|---|---|---|
| 0 | 0 | A=1 LY=-100 | erster Sprung, Stick zurück |
| 1 | 100 | A=0 | |
| 2 | 50 | A=1 | Backflip-Dodge |
| 3 | 200 | A=0 LY=100 | Flip-Cancel, Stick nach vorn |
| 4 | 150 | RB=1 B=1 | Air Roll rechts zum Aufrichten, Boost |
| 5 | 450 | END | Gesamtdauer 950 ms |

## Arbeitspakete

Für alle Abnahmen gilt dieser Befehl als `B`: `tools\dev.cmd <arch> <cfg> [test]`. Das Skript entsteht in SV-MAKRO-1. Es sucht VS per vswhere, ruft vcvarsall auf und dann `Build.ps1 … -SkipBuildToolsSetup 1 [-RunTests]`.

Die Warnungsprüfung `W` heißt: Das Bau-Log enthält keine `warning C` in neuen oder geänderten Dateien. Ausgenommen sind die 14 vorbestehenden Warnungen aus der Vorbedingungstabelle.

### SV-MAKRO-1: Gerüst, Bau- und Test-Infrastruktur, Verträge, Assist/Capture-Parsing
- **Rolle:** team-developer. **Review:** team-reviewer (Bau/Gate, Verträge).
- **Abhängigkeit:** keine. **Gruppe:** S0 (seriell).
- **Dateien:**
  - Bau und CI: `Build.ps1`, `tools/dev.cmd` (neu), `.github/workflows/main.yml`
  - libstadia: `libstadia/include/stadia.h`, `libstadia/src/stadia.c`
  - neu in `stadia-vigem/include/`: `pad.h`, `macro.h`, `keys.h`, `macro_engine.h`, `macro_rec.h`, `macro_templates.h`, `app_api.h`, `ui.h`, `ui_pages.h`, `runtime.h`, `config_store.h`
  - neu in `stadia-vigem/core/`: `pad_map.c` sowie die Stubs `macro_format.c`, `keys_build.c`, `macro_engine.c`, `macro_rec.c`, `macro_templates.c`
  - `stadia-vigem/src/`: `main.c` und die Stubs `ui_settings.c`, `ui_macros.c`, `app_api.c`
  - Tests: `tests/tinytest.h`, `tests/test_pad.c`, `tests/test_stadia_parse.c`
  - Plan: `docs/plan/PAKET-MAKRO-1.md`
- **Schritte:**
  1. `git switch -c feature/ui-settings`. Dann `git submodule update --init` (B1). Den Baseline-Bau mit `B x64 RELEASE` bestätigen. Den Plan committen.
  2. `tools/dev.cmd` anlegen.
  3. Build.ps1 anpassen:
     - Hilfsfunktion `Invoke-Native`: prüft nach jedem cl/lib/rc `$LASTEXITCODE` und bricht mit `exit 1` ab.
     - `stadia-vigem/core/*.c` in den Exe-Bau aufnehmen.
     - Ziel `Invoke-Build-Tests`: je `tests/test_*.c` ein Exe in `bin/tests/`, gelinkt mit `core/*.c` und `bin/libstadia-<arch>.lib`. Zusätzliche Quellen kommen aus einer optionalen ersten Zeile `// LINK: <Dateien relativ zum Repo>` (für SV-MAKRO-5). Wenn es keine Testdateien gibt, ist das kein Fehler.
     - Schalter `-RunTests`: führt die Test-Exe aus, summiert die Fehler, `exit 1` bei Fehlern.
     - Der Positionsaufruf `.\Build.ps1 RELEASE x64 $True` bleibt gültig.
  4. CI: Schritt „Run tests (x64)“ nach dem x64-Bau ergänzen.
  5. `stadia_parse_report()` in stadia.c herauslösen: Länge ≥ 10, Header 0x03, Assist = Byte 2 Bit 1, Capture = Bit 0. Neue Konstanten in stadia.h. Optionaler Callback `stadia_raw_report_callback` (Default NULL).
  6. Das Mapping aus main.c:304-325 verhaltensgleich nach `core/pad_map.c` verschieben. `main.c` wandelt `pad_state` in `XUSB_REPORT` um.
  7. main.c erweitern:
     - Argumente `--settings` (öffnet das Fenster beim Start), `--no-devices` (keine Geräteaufzählung), `--debug-reports` (`AllocConsole`, Rohbytes 1-3 bei Änderung in Hex);
     - Tray-Eintrag „Einstellungen…“ (Array 5 → 6), ruft `ui_settings_show()`.
  8. Vertrags-Header gemäß Skizze anlegen, dazu linkfähige Stubs (Stub-UI zeigt eine MessageBox, `app_api` arbeitet im Speicher, Vorlagen-Anzahl 0).
- **Abnahme:**
  - `B x64 RELEASE test` → Exit 0. Ausgabe enthält `test_pad: OK` und `test_stadia_parse: OK`. `bin\stadia-vigem-x64.exe` existiert.
  - `B x86 RELEASE` → Exit 0. `stadia-vigem-x86.exe` und `stadia-tester-x86.exe` existieren.
  - CI-Stil nach vcvarsall: `powershell -NoProfile -Command "& .\Build.ps1 RELEASE x64 $True"` → Exit 0.
  - `test_stadia_parse` deckt ab: `{03,08,02,00,80,80,80,80,00,00}` → nur ASSIST; Byte 2 = `01` → nur CAPTURE; `10` → STADIA_BTN; Länge 9 → abgelehnt.
  - `test_pad` vergleicht jedes Stadia-Bit mit dem erwarteten XUSB-Bit. Sticks: 0 → -32767, 128 → 0, 255 → 32767; Y invertiert.
  - `W` gilt.
  - `bin\stadia-vigem-x64.exe --no-devices --settings` zeigt die Stub-MessageBox (Screenshot) und lässt sich beenden (Kill der gestarteten PID).
  - `git push -u origin feature/ui-settings` → Branch existiert remote.
- **Gegenprobe (Wegwerfkopie im Scratchpad, nicht im Repo):**
  - Syntaxfehler in `core/pad_map.c` → Build.ps1 Exit ≠ 0, kein Linkschritt danach.
  - Erwartung in `test_pad.c` verfälscht → `-RunTests` Exit 1.
- **Abbruch:**
  - Baseline-Bau vor Änderungen nicht grün;
  - der Mapping-Test zeigt eine Verhaltensänderung;
  - der CI-Positionsaufruf bricht.
  In jedem Fall stoppen und dem Koordinator melden.

### SV-MAKRO-2: Datenmodell, Format (Parser, Serializer, Validierung), Tastenkombis
- **Rolle:** team-developer. **Review:** team-reviewer kurz (Persistenz, Datenverlust).
- **Abhängigkeit:** 1. **Gruppe:** A.
- **Dateien:** `stadia-vigem/core/macro_format.c`, `stadia-vigem/core/keys_build.c`, `stadia-vigem/include/macro.h`, `stadia-vigem/include/keys.h` (nur additiv), `tests/test_format.c`, `tests/test_keys.c`.
- **Schritte:**
  1. Datei und DSL nach dem Abschnitt „Makro-Format“ parsen und serialisieren. BOM tolerieren, doppelte `step=` zulassen, unbekannte Schlüssel ignorieren, Fehler mit Zeilennummer melden.
  2. Clamps und Defaults umsetzen (`jitter_ms` fehlt → 0, > 10 → 10 mit Warnung). `version>1` → `read_only`. Grenzen und Konflikte in `config_validate`.
  3. `key_combo_parse/format`: Namen CTRL, SHIFT, ALT, WIN, A-Z, 0-9, F1-F24, SNAPSHOT, ESC, TAB, SPACE, ENTER, Pfeiltasten, INSERT, DELETE, HOME, END, PRIOR, NEXT sowie `0xNN`; lokalisierte Anzeige („Strg+Umschalt+F13“).
  4. `keys_build_inputs` umsetzen: Modifier und Taste in fester Reihenfolge, Loslassen umgekehrt, EXTENDEDKEY-Tabelle.
- **Abnahme:** `B x64 RELEASE test` → `test_format: OK`, `test_keys: OK`. Pflichtfälle:
  - Roundtrip parse → serialize → parse ist identisch;
  - `jitter_ms=15` → 10 mit Warnung; `-3` → 0; fehlt → 0;
  - `version=2` → `read_only = TRUE`;
  - kaputte Zeile 7 → `diag.line == 7`, übrige Makros geladen;
  - zwei aktive Makros mit `trigger=LEFT` → Konflikt;
  - ASSIST-Makro bei aktiver Assist-Bindung → Konflikt;
  - Makro ohne END → Fehler;
  - `WIN+ALT+SNAPSHOT` → `mods=WIN|ALT`, `vk=0x2C`;
  - INPUT-Folge für `CTRL+SHIFT+F13` beim Drücken: LCtrl↓, LShift↓, F13↓; beim Loslassen: F13↑, LShift↑, LCtrl↑.
  - Außerdem gilt `W`.
- **Gegenprobe (Wegwerfkopie):** Jitter-Clamp entfernen → `test_format` rot. Reihenfolge beim Loslassen umdrehen → `test_keys` rot.
- **Abbruch:** Wenn `macro.h` inkompatibel geändert werden müsste (SV-MAKRO-3/5/6/7 bauen darauf auf) → stoppen, Koordinator.

### SV-MAKRO-3: Makro-Engine mit Jitter und Makro-Recorder (rein, Fake-Uhr)
- **Rolle:** team-developer-deep. **Review:** team-reviewer (Kernlogik, Timing).
- **Abhängigkeit:** 1. **Gruppe:** A.
- **Dateien:** `stadia-vigem/core/macro_engine.c`, `stadia-vigem/core/macro_rec.c`, `stadia-vigem/include/macro_engine.h`, `stadia-vigem/include/macro_rec.h`, `tests/test_engine.c`, `tests/test_rec.c`.
- **Schritte:**
  1. Engine nach Ansatz 1 bauen: Flanken, Besitz-Maske, Overlay, Unterdrückung der Auslöser, Modi `once`/`repeat`, ein Makro pro Controller, Key-Events für `MACRO_KEYS` und für die Assist/Capture-Bindungen, `paused`, `release_all`.
  2. Absolute Deadlines in µs mit Nachholen bei Verspätung.
  3. `me_jitter_delay` mit xorshift32 nach der Jitter-Regel.
  4. Recorder nach Ansatz 3. Testmakros werden im Test programmatisch gebaut, es gibt keine Abhängigkeit vom Parser.
- **Abnahme:** `B x64 RELEASE test` → `test_engine: OK`, `test_rec: OK`. Pflichtfälle:
  - Schritte greifen bei Jitter 0 exakt zur Deadline;
  - späte Ticks (+3 ms) verschieben die Folge-Deadlines nicht;
  - besessene Kanäle überschreiben den Spieler, alle anderen werden durchgereicht;
  - der Auslöser ist unterdrückt;
  - Loslassen bricht `once` nicht ab; `repeat` wiederholt, solange gehalten;
  - ein zweiter Auslöser während des Laufs wird ignoriert;
  - `me_set_config` stoppt das laufende Makro und liefert Key-Ups;
  - Jitter mit Delays {0,1,3,4,25,92,490,60000} × Jitter {0..12} × 10 000 Ziehungen: Ergebnis immer in `[d-j, d+j]` mit `j = min(J, 10, d/4)`; 0 bleibt 0; bei J = 0 bit-identisch und der PRNG bleibt unverändert; beide Ränder werden erreicht; gleicher Seed ergibt gleiche Folge; Deadlines monoton, Anwendungsreihenfolge = Listenreihenfolge;
  - Recorder: synthetischer Strom mit Rauschen ±2 % → keine Extra-Schritte, Grenze 512 eingehalten, END = letzte Änderung + 50 ms.
  - Außerdem gilt `W`.
- **Gegenprobe (Wegwerfkopie):** jeweils muss ein Test rot werden, wenn
  - der Clamp entfernt wird;
  - `deadline = now + d` statt `deadline_prev + d` gerechnet wird (Drift-Test);
  - die Auslöser-Unterdrückung fehlt.
- **Abbruch:** Wenn deterministische Tests nicht ohne echte Uhr formulierbar sind oder der Vertrag nicht reicht → zurück an den Planer.

### SV-MAKRO-4: Einstellungsfenster, Tasten-Tab, Hotkey-Recorder, Manifest, Dialog-Navigation im Tray-Loop
- **Rolle:** team-developer. **Review:** nein.
- **Abhängigkeit:** 1. **Gruppe:** A.
- **Dateien:** `stadia-vigem/src/ui_settings.c` (ersetzt den Stub), `stadia-vigem/src/ui_keys_tab.c`, `stadia-vigem/src/ui_hotkey.c`, `stadia-vigem/include/ui.h`, `stadia-vigem/include/ui_pages.h`, `stadia-vigem/src/tray.c`, `stadia-vigem/include/tray.h`, `stadia-vigem/res/res.rc`, `stadia-vigem/res/app.manifest`.
- **Schritte:**
  1. Fenster mit Tabs nach Ansatz 5 bauen. Fenstertitel „Stadia-ViGEm – Einstellungen“.
  2. Fester EAC/ToS-Hinweis: „Hinweis: Rocket League nutzt Easy Anti-Cheat. Makros und automatisierte Eingaben können je nach Spielmodus gegen die Nutzungsbedingungen von Psyonix/Epic verstoßen. Nutzung auf eigene Verantwortung.“
  3. Tasten-Tab mit Hotkey-Recorder (LL-Hook, nur während der Aufnahme) und manueller Wahl. Übernehmen ruft `app_api->apply_config`.
  4. Der Makro-Tab ruft `ui_macros_page_create` auf (vorerst Stub aus SV-MAKRO-1).
  5. `tray_set_dialog(HWND)` einführen; `tray_loop` ruft `IsDialogMessage`.
  6. Manifest (Common Controls v6, `dpiAware`) als `1 24 "app.manifest"` in res.rc; Koordinaten nach DPI skalieren. Meldet der Linker ein doppeltes Manifest, `/link /MANIFEST:NO` für dieses Ziel nutzen.
  7. Ein zweiter Klick auf „Einstellungen…“ bringt das offene Fenster nach vorn, statt ein zweites zu öffnen.
- **Abnahme:**
  - `B x64 RELEASE test` und `B x86 RELEASE` → Exit 0; `W` gilt.
  - `bin\stadia-vigem-x64.exe --no-devices --settings` lässt sich per UIA-Skript (Scratchpad) prüfen: Fenstertitel wie oben, TabItems „Tasten“ und „Makros“, Text enthält „Easy Anti-Cheat“, Zeilen „Assist“ und „Capture“ vorhanden. Der Screenshot liegt im Scratchpad.
  - Ablauf UIA plus `SendInput`: „Aufnehmen“ bei Assist, dann `Strg+Umschalt+F13` → Anzeige „Strg+Umschalt+F13“. Tab-Taste wechselt den Fokus. Das Tray-Menü öffnet weiter.
- **Gegenprobe:**
  - Esc während der Aufnahme → alte Kombi bleibt.
  - Nach 10 s ohne Taste → Aufnahme endet, Kombi unverändert, normales Tippen in einem Editor funktioniert (Hook ist weg).
- **Abbruch:** Das Tray-Menü oder die Geräteerkennung (`WM_DEVICECHANGE`) reagiert nach der Loop-Änderung nicht mehr → zurückrollen, melden.

### SV-MAKRO-5: Laufzeit-Integration (Timer-Thread, Locks, Persistenz, SendInput, Verdrahtung in main.c)
- **Rolle:** team-developer-deep. **Review:** team-reviewer (Threading, Lebensdauer, Datenverlust).
- **Abhängigkeit:** 1, 2, 3 (Vorlagen über den Stub-Vertrag, real nach 7). **Gruppe:** B.
- **Dateien:** `stadia-vigem/src/macro_runtime.c`, `stadia-vigem/include/runtime.h`, `stadia-vigem/src/config_store.c`, `stadia-vigem/include/config_store.h`, `stadia-vigem/src/keys_send.c`, `stadia-vigem/src/app_api.c` (ersetzt den Stub), `stadia-vigem/src/main.c`, `tests/test_config_store.c`, `tests/test_runtime.c` (die beiden Tests linken die nötigen `src/`-Dateien explizit; die Liste kommt per Kopfkommentar `// LINK: …` ins Build-Ziel, das SV-MAKRO-1 dafür vorsieht).
- **Schritte:**
  1. Runtime nach Ansatz 1:
     - Slots mit SRW-Lock je Gerät;
     - ein Timer-Thread mit HighRes-Timer, Fallback auf den normalen Timer mit Debuglog-Warnung, Thread-Priorität `THREAD_PRIORITY_HIGHEST`;
     - `rt_apply_config` klont die Konfig je Slot;
     - Key-Ups beim Entfernen, bei Konfig-Wechsel und beim Beenden.
  2. main.c verdrahten:
     - `update_cb` hält den Shared-Lock bis nach `rt_on_input` (behebt den Race main.c:295/302);
     - `add_device` ruft `rt_device_add`, `remove_device` ruft `rt_device_remove` vor `free`;
     - `publish` wandelt in `XUSB_REPORT` um und ruft ViGEm;
     - Start lädt die Konfig, Ende ruft `rt_shutdown`.
  3. `config_store` nach Ansatz 2. Beim Erststart wird die Datei mit allen Vorlagen angelegt (deaktiviert). Das Verzeichnis lässt sich per `STADIA_VIGEM_CONFIG_DIR` umlenken.
  4. `keys_send.c` ruft `SendInput` und loggt, wenn der Rückgabewert kleiner ist als die Zahl der Events.
  5. `app_api` real: Recorder-Ablauf mit pausierter Engine.
- **Abnahme:** `B x64 RELEASE test` → `test_config_store: OK`, `test_runtime: OK`.
  - `test_config_store` (temporäres Verzeichnis): atomares Schreiben (keine `.tmp`-Reste); kaputte Datei → `.bad-*` angelegt und Defaults geladen; `version=2` → SHA-256 der Datei vor und nach `apply_config` identisch.
  - `test_runtime` (Fake-Publish mit Canary): 1000 Zyklen Gerät hinzufügen/entfernen bei laufendem Makro → kein Hänger innerhalb von 10 s, kein Publish nach `rt_device_remove`; Key-Up bei Entfernen während einer gehaltenen Kombi. Nur grobe Zeitgrenzen (Gesamtdauer ±50 ms), damit der Test in der CI nicht flackert.
  - `set STADIA_VIGEM_CONFIG_DIR=<Scratchpad>` und `bin\stadia-vigem-x64.exe --no-devices --settings` → `settings.ini` mit 4 deaktivierten Vorlagen. Nach dem Beenden läuft kein Prozess mehr.
  - `B x86 RELEASE` → Exit 0; `W` gilt.
- **Gegenprobe (Wegwerfkopie):** Slot-Lock in `rt_device_remove` entfernen → `test_runtime` meldet einen Publish nach dem Entfernen. Atomares Schreiben durch direktes Schreiben ersetzen und das Schreiben abbrechen → `test_config_store` rot.
- **Abbruch:** Hänger oder Deadlock im Stresstest, der sich nur durch Eingriffe in den libstadia-Lebenszyklus beheben ließe (F1/F2) → stoppen, Entscheidung beim Koordinator. Niemals ins echte `%APPDATA%` schreiben.

### SV-MAKRO-6: Makro-Tab und Makro-Editor
- **Rolle:** team-developer. **Review:** nein.
- **Abhängigkeit:** 1, 2, 4. **Gruppe:** B.
- **Dateien:** `stadia-vigem/src/ui_macros.c` (ersetzt den Stub), `stadia-vigem/src/ui_macro_edit.c`.
- **Schritte:**
  1. ListView nach Ansatz 5. Die Checkbox übernimmt sofort; bei einem Konflikt wird sie zurückgesetzt und eine Meldung erscheint.
  2. Menü „Vorlagen hinzufügen“ über `macro_templates_*`.
  3. Editor nach Ansatz 5:
     - Zufallsabweichung als UpDown mit Bereich 0-10 und Erklärung: „variiert die Wartezeiten zwischen den Schritten um bis zu ± N ms; Werte, Tasten und Reihenfolge bleiben gleich“;
     - Schritt-Edit mit Hilfetext und „Prüfen“ (`steps_parse`; die Fehlerzeile wird markiert);
     - „Aufnehmen/Stopp“ über `app_api->rec_*` mit Statusanzeige;
     - Typ Tastenkombination nutzt `ui_hotkey.c`;
     - Übernehmen ist nur bei fehlerfreier Prüfung und ohne Konflikt möglich.
- **Abnahme:** `B x64 RELEASE test` und `B x86 RELEASE` → Exit 0; `W` gilt. UIA-Skript (Scratchpad, `--no-devices --settings`, Konfig-Verzeichnis im Scratchpad):
  - Spalten Name, Auslöser, Typ, Modus, Jitter vorhanden;
  - „Vorlagen hinzufügen“ → 4 Einträge, alle ohne Haken;
  - Editor „Speedflip links“ → Schritt-Text enthält `END`, Jitter = 2;
  - Eingabe 15 → UpDown zeigt 10;
  - Zeile `abc` → Übernehmen gesperrt, Meldung nennt die Zeilennummer;
  - Screenshot von Liste und Editor im Scratchpad.
- **Gegenprobe:** Zwei Makros auf `LEFT`, zweites anhaken → Ablehnung mit Meldung, Haken wieder entfernt.
- **Abbruch:** Der Vertrag `app_api.h` reicht nicht → Koordinator (kein eigenmächtiges Ändern).

### SV-MAKRO-7: Rocket-League-Vorlagen
- **Rolle:** team-developer-haiku. **Review:** nein.
- **Abhängigkeit:** 1, 2. **Gruppe:** B.
- **Dateien:** `stadia-vigem/core/macro_templates.c` (ersetzt den Stub), `stadia-vigem/include/macro_templates.h` (nur additiv), `tests/test_templates.c`.
- **Schritte:**
  1. Vier Vorlagen als DSL-Text exakt nach den Tabellen anlegen; jede bekommt einen Kopfkommentar mit Quelle und „unverifiziert, am Setup feinjustieren“.
  2. `macro_templates_get` parst die Vorlage mit `steps_parse` und setzt `template_id`, `jitter_ms=2`, `enabled=0`, `trigger=NONE`.
- **Abnahme:** `B x64 RELEASE test` → `test_templates: OK`. Pflichtfälle:
  - alle 4 parsen fehlerfrei und enden mit END;
  - jedes Delay ist 0 oder ≥ 25 ms;
  - Gesamtdauern: Speedflip 1607 ms (links und rechts), Fast Aerial 525 ms, Half Flip 950 ms;
  - Spiegel-Invariante: rechts = links mit `LX → -LX` und `LT=255 → RB=1`;
  - links nutzt LT, nicht RB, rechts umgekehrt;
  - nur die Kanäle {A, B, RB, RT, LT, LX, LY};
  - `jitter_ms == 2`.
  - Außerdem gilt `W`.
- **Gegenprobe (Wegwerfkopie):** Bei Speedflip rechts ein `LX` nicht spiegeln → Test rot.
- **Abbruch:** Die DSL ist mehrdeutig oder der Parser lehnt gültige Tabellenwerte ab → Koordinator (Vertrag von SV-MAKRO-2).

### SV-MAKRO-8: End-to-End ohne Stadia-Hardware, Dokumentation, Hardware-Checkliste
- **Rolle:** team-developer. **Review:** team-reviewer (Abschluss-Review über den Gesamtdiff `master...feature/ui-settings`).
- **Abhängigkeit:** 1-7. **Gruppe:** S3 (seriell).
- **Dateien:** `tests/e2e/macro_e2e.c`, `Build.ps1` (Schalter `-E2E`, außerhalb von `-RunTests`, nicht in der CI), `README.md`, `docs/plan/PAKET-MAKRO-1.md` (Status-Nachtrag).
- **Schritte:**
  1. Harness bauen: ViGEm-Client, virtuelles X360-Pad, `macro_runtime` mit eigenem Publish, XInput-Rückleser (Polling ~1 kHz, QPC) und CSV im Scratchpad.
     - Läuft `RocketLeague.exe`, bricht der Harness ab (Prozessliste prüfen).
     - Die XInput-Slot-Nummer wird über einen Vorher/Nachher-Vergleich ermittelt.
     - Schalter `--timer=sleep` dient der Gegenprobe.
  2. README ergänzen:
     - Abschnitt Einstellungen/Makros mit Format und DSL-Kurzreferenz;
     - Vorlagen-Belegung und Feinjustierung;
     - EAC/ToS-Hinweis;
     - Quellen und Attribution (E8);
     - HidHide-Hinweis: neuer Exe-Pfad muss auf die Whitelist;
     - Hinweise zu `--debug-reports`, `--settings`, `--no-devices`.
  3. Hardware-Checkliste H1-H4 in die README aufnehmen.
  4. Nur falls E5 = a: `gh workflow run CI --ref feature/ui-settings` und das Ergebnis abwarten.
- **Abnahme:**
  - `B x64 RELEASE test` und `B x86 RELEASE` → Exit 0.
  - `bin\tests\macro_e2e-x64.exe` → Exit 0. Bei Jitter 0 und n = 20 je Vorlage: p95 |Ist - Soll| ≤ 2 ms und max ≤ 6 ms je Schrittwechsel. Bei Jitter 2: jede Abweichung ≤ j_eff + 2 ms. Unterdrückung des Auslösers nachgewiesen.
  - `git status` sauber, Branch gepusht.
  - Review ohne offene Blocker.
- **Gegenprobe:** `macro_e2e-x64.exe --timer=sleep` → p95 > 8 ms; der Test erkennt also schlechte Timer.
- **Abbruch:** ViGEmBus nicht erreichbar oder ein Spiel läuft → E2E als „nicht gelaufen“ mit Grund melden, nichts vortäuschen.

**Hardware-Checkliste (nur Nutzer, nach E7):**
- **H1:** `stadia-vigem-x64.exe --debug-reports`, dann Assist und Capture über Bluetooth und USB drücken. Byte 2 muss sich auf `02` bzw. `01` ändern; sonst die Werte melden.
- **H2:** Assist/Capture-Kombi auf eine harmlose Kombi legen (z. B. `Strg+Umschalt+F13`) und im Editor prüfen; danach `Win+Alt+Druck` (Game Bar).
- **H3:** Vorlagen in Rocket League im Freeplay bzw. mit dem SpeedFlipTrainer testen und die Delays feinjustieren.
- **H4:** Controller während einer gehaltenen Assist-Kombi trennen → keine hängende Taste.

## Reihenfolge und Parallelgruppen

```
S0: SV-MAKRO-1
 └─► Gruppe A (parallel, 3): SV-MAKRO-2 | SV-MAKRO-3 | SV-MAKRO-4
      └─► Gruppe B (parallel, 3): SV-MAKRO-5 (braucht 2,3) | SV-MAKRO-6 (braucht 2,4) | SV-MAKRO-7 (braucht 2)
           └─► S3: SV-MAKRO-8 (braucht 1-7)
```

- **Abhängigkeiten:** 2←1; 3←1; 4←1; 5←1,2,3; 6←1,2,4; 7←1,2; 8←1..7.
- **Dateien:** Innerhalb einer Gruppe teilen sich die Pakete keine Datei, die Zuordnung steht in den Dateilisten. `Build.ps1` fassen nur SV-MAKRO-1 und 8 an. `main.c` fassen nur 1 und 5 an. `macro.h` gehört ab Gruppe A SV-MAKRO-2 (nur additiv).
- **Integration:**
  1. Jedes parallele Paket arbeitet in einem eigenen `git worktree` auf einem lokalen Branch `wip/sv-makro-N`, abgezweigt vom aktuellen `feature/ui-settings`. Im Worktree einmal `git submodule update --init`. Grund: Build.ps1 baut fest nach `bin/` und `obj/`, parallele Bauten in einem Baum würden kollidieren.
  2. Ist ein Paket fertig, rebased der Koordinator `wip/sv-makro-N` auf `feature/ui-settings`; die Dateien sind disjunkt, also ohne Konflikt.
  3. Danach im integrierten Stand `B x64 RELEASE test` und `B x86 RELEASE`.
  4. Dann Fast-Forward von `feature/ui-settings`, Commit „SV-MAKRO-N: …“ und Push.
  5. `wip/*` bleibt lokal und wird danach gelöscht.

## Konventionen

- **Code:** C wie im Bestand: 4 Leerzeichen, Allman-Klammern, `snake_case`, Dateikopf `/* name.c -- Zweck. */`. Im Win32-Code `TCHAR`/`TEXT()`, in `core/` explizit `WCHAR`. Neue Libs per `#pragma comment(lib, …)`. In neuem Code sichere CRT-Funktionen (`_s`). Keine neuen Warnungen unter `/W4`. Keine Abhängigkeiten außer dem Windows SDK.
- **`core/`:** keine Seiteneffekte. Kein I/O, keine Threads, keine UI-Aufrufe. Uhr und Seed nur als Parameter.
- **Texte:** Neue UI-Texte auf Deutsch. Die bestehenden englischen Tray-Einträge „Refresh“ und „Quit“ bleiben. Der Jitter heißt in der UI „Zufallsabweichung (± ms)“ und wird nur als Timing-Variation beschrieben.
- **Bauen:** Immer über `tools\dev.cmd`. Build.ps1 nie ohne `-SkipBuildToolsSetup` aufrufen (sonst Installation aus der PSGallery).
- **Testen:** Nie ins echte `%APPDATA%` schreiben (`STADIA_VIGEM_CONFIG_DIR`). Den echten Controller nicht öffnen (`--no-devices`). Die installierte Instanz nicht beenden (das entscheidet der Nutzer, E7). Wegwerfkopien und Screenshots gehören in den Scratchpad, nicht ins Repo.
- **Git:**
  - Commit nur mit grünen gezielten Tests und mit den Commit-Fußzeilen aus der Sitzungsvorgabe.
  - Nach jedem Paket pushen. Nie nach `master` mergen, kein Force-Push auf `feature/ui-settings`.
  - Den Plan bei Abweichungen im Abschnitt „Status“ (SV-MAKRO-8) nachtragen.
- **Logging:** `OutputDebugStringW` mit dem Präfix `[stadia-vigem] ` in Fehlerpfaden, die Konsole nur mit `--debug-reports`.

## Entscheidungspunkte / Offene Fragen mit Empfehlung

| Nr | Frage | Optionen und Folgen | Empfehlung | Vorgabe ohne Antwort |
|---|---|---|---|---|
| E1 | Was passiert mit der Auslöser-Taste im Spiel? | (a) Immer unterdrückt, solange ein aktiviertes Makro auf ihr liegt: eindeutig, die Taste geht für das Spiel verloren. (b) Wird durchgereicht: Doppelwirkung im Spiel. (c) Pro Makro wählbar: mehr UI und Tests. | a | a |
| E2 | Welche Auslöser sollen die Vorlagen vorbelegt haben? | (a) Keine, Vorlagen deaktiviert, der Nutzer wählt: sicher. (b) D-Pad ←/→/↑/↓: kollidiert mit dem Schnell-Chat von RL. (c) Assist/Capture für zwei Vorlagen: kollidiert mit den Tastenbindungen. | a | a |
| E3 | Wie wird ein Schritt bearbeitet? | (a) Text-DSL mit „Prüfen“ plus Aufnahme: wenig Code, nutzt den Parser mit. (b) Grafischer Editor: ein Paket mehr, etwa doppelter UI-Aufwand. | a | a |
| E4 | Gibt es „Hotkey“-Einträge im Makro-Bereich? | (a) Ja, als Typ „Tastenkombination“: Controller-Taste → Tastatur, nutzt die Assist/Capture-Technik mit. (b) Nein, nur Controller-Makros. | a | a |
| E5 | Soll die Remote-CI auf dem Feature-Branch laufen? | (a) Einmal am Ende per `gh workflow run CI --ref feature/ui-settings`: öffentliches Repo, keine Minutenkosten; Actions auf dem Fork müssen eventuell erst freigeschaltet werden; ist eine externe Aktion. (b) Nie, nur lokale x86- und x64-Bauten: Der Test-Schritt in der CI bleibt bis zu einem späteren PR unverifiziert. (c) Trigger dauerhaft auf `feature/**` erweitern: ändert den Workflow. | a | b |
| E6 | Darf der E2E-Test kurzzeitig ein virtuelles X360-Pad auf dem Rechner anlegen? | (a) Ja, nur wenn kein Spiel läuft: echter Timing-Beleg. (b) Nein: Timing nur über Unit-Tests belegt, Stufe „scoped verified“. | a | a |
| E7 | Wie wird mit echter Hardware geprüft? | (a) Der Nutzer beendet die installierte Instanz und nimmt `bin\stadia-vigem-x64.exe` in die HidHide-Whitelist auf (Systemkonfiguration, Nutzeraktion). (b) Der Dev-Build wird über den freigegebenen Pfad kopiert: überschreibt die installierte Version, Backup nötig. (c) Keine Hardwaretests: Status „implementiert, ohne Hardware verifiziert“. | a | c |
| E8 | Wie werden Timing-Werte aus `tynidev/SpeedFlipTrainer` (GPL-3.0) genutzt? | (a) Nur Zahlenwerte übernehmen, eigene Implementierung, Quellenangabe in README und Vorlagenkommentar (keine Rechtsberatung). (b) Eigene Startwerte ohne diese Quelle: schlechter belegt. | a | a |

## Annahmen

- **A1:** Rocket-League-Belegung: A = Sprung, B = Boost, RT = Gas, X = Powerslide, Y = Ball-Cam. LT = Air Roll links, RB = Air Roll rechts (laut Nutzer; die Rückwärtsfahrt liegt damit woanders und wird durchgereicht). Stick nach vorn = `+LY`. Die Standard-Dodge-Deadzone ist 0,5. Die Standardbelegung ist nicht offiziell belegt.
- **A2:** Die Einstellungen gelten global für alle Controller, jedes Gerät hat eine eigene Engine-Instanz.
- **A3:** Pro Controller läuft ein Makro. Ein erneuter Auslöser während des Laufs wird ignoriert. Loslassen bricht `once` nicht ab.
- **A4:** Auslöser ist genau eine Digitaltaste des Stadia-Controllers (inkl. Assist/Capture), keine Analog-Trigger (L2/R2 sind belegt).
- **A5:** Die Jitter-Kappe von 25 % je Wartezeit ergänzt die Nutzervorgabe, damit kurze Phasen nicht kaputtgehen.
- **A6:** Übernehmen speichert sofort. Der Editor hat OK und Abbrechen.
- **A7:** Die Konfigurationsdatei liegt unter `%APPDATA%\Stadia-ViGEm\settings.ini` (UTF-8) und lässt sich in Tests umlenken.
- **A8:** Der Recorder nimmt die X360-Kanäle auf. Seine zeitliche Auflösung entspricht der (unbekannten) Report-Rate des Controllers.
- **A9:** Kombis werden mit den linken Modifiern gesendet. Halten wird gespiegelt, es gibt keine Auto-Wiederholung.
- **A10:** Die Vorlagen-Startwerte beruhen auf 120-Hz-Physik. Asynchron gesendete Phasen sind mindestens 25 ms lang.
- **A11:** Rollen nach Nutzervorgabe: Haiku nur für das eng spezifizierte Paket SV-MAKRO-7, Deep für Engine und Runtime.

## Risiken

| Risiko | Erkennung | Rückweg |
|---|---|---|
| EAC/ToS: Makros können gegen die Nutzungsbedingungen von Psyonix/Epic verstoßen | Der Hinweistext ist in der UI sichtbar (UIA-Abnahme in SV-MAKRO-4) | Makros einzeln oder alle abschalten, Vorlagen sind standardmäßig aus; keine Spiel-Erkennung (Nutzerentscheidung); der Jitter ist keine Umgehungslogik und wird nicht so beschrieben |
| Timing der Vorlagen trifft im Spiel nicht (Bot-Werte tick-synchron, Makro asynchron; ViGEm/XInput-Latenz, FPS, Eingabeabtastung) | H3 im Freeplay bzw. SpeedFlipTrainer | Delays im Editor anpassen; Vorlage über `template_id` neu hinzufügen; Gegenquellen in „Recherche“ |
| Jitter der Windows-Timer | E2E p95/max; gemessen: HighRes p99 ≈ 1 ms, Ausreißer bis 4 ms | Absolute Deadlines (kein Aufsummieren), Thread-Priorität HIGHEST; Fallback-Timer mit Warnung; bei Verfehlen der E2E-Grenzen Abbruch von SV-MAKRO-8 und Neubewertung |
| Keine Hardware im Zugriff (HidHide, laufende Instanz), Bluetooth-Layout von Assist/Capture unbelegt | B2; H1 mit `--debug-reports` | E7; die Bits sind in `stadia_parse_report` als Konstanten anpassbar |
| `SendInput` scheitert still in Fenster mit höherer Integrität (UIPI) bzw. ist bei geschützten Kombis wirkungslos | Rückgabewert < n → Debuglog; UI-Warnung für `Win+L` | App bei Bedarf mit gleicher Integrität starten; andere Kombi wählen |
| Hängende Tasten bei Trennen, Konfig-Wechsel oder Beenden | `test_runtime`, H4 | Key-Ups in allen Abbaupfaden; „Refresh“/„Quit“ geben frei |
| LL-Hook bleibt aktiv oder blockiert die Tastatur | Gegenprobe SV-MAKRO-4 (Timeout, Esc) | Hook nur während der Aufnahme; Unhook in allen Pfaden; Windows entfernt Hooks beim Prozessende |
| Deadlock oder Use-after-free durch den zweiten Schreiber (Timer-Thread) | Stresstest `test_runtime`, Review | Feste Lock-Reihenfolge; Commit zurücknehmen (`git revert`); F1 bleibt bekannt und separat |
| Verlust von Einstellungen | `test_config_store` | Atomares Schreiben; Backup `.bad-*`; `version>1` wird nur gelesen |
| Parallele Bauten in einem Baum kollidieren | Seltsame Link-Fehler | Worktrees je Paket (siehe Integration) |
| Die CI deckt den Branch nicht ab; alte Actions | `gh run list` leer | E5; lokale x86- und x64-Bauten sind Pflicht |
| Lizenz der übernommenen Werte (GPL-3.0-Quelle) | Review SV-MAKRO-8 | E8: nur Zahlen, Quellenangabe |

## Verworfene Ansätze

- **Makro im Input-Callback ausführen:** Blockiert das HID-Lesen oder stockt ohne neue Reports, weil die Report-Rate unbekannt ist.
- **`timeBeginPeriod(1)`+`Sleep` oder `timeSetEvent`:** Ändert die Timer-Auflösung systemweit, und die Multimedia-Timer sind veraltet. Gemessen: `Sleep(1)` = +14 ms.
- **Busy-Wait-Thread:** Belegt dauerhaft einen ganzen Kern.
- **Ein Timer-Thread pro Gerät:** Kein Nutzen bei höchstens 4 Geräten, nur mehr Synchronisation.
- **JSON von Hand:** Mehr Parser- und Escape-Code ohne Gewinn.
- **`Get/WritePrivateProfileString`:** Keine doppelten Schlüssel, nicht atomar.
- **Registry:** Nicht sicherbar und nicht teilbar.
- **`HOTKEY_CLASS`-Control:** Kein Win-Modifier, keine Druck-Taste.
- **`WM_KEYDOWN` im fokussierten Control:** Win öffnet das Startmenü, Druck liefert kein KEYDOWN.
- **.rc-Dialogvorlagen:** Eine zentrale res.rc wäre eine geteilte Datei und verhindert parallele Pakete.
- **Modale `DialogBox` aus dem Tray-Callback:** Verschachtelte Loop in `WM_COMMAND`, Wiedereintritt.
- **Eigener UI-Thread:** Zweite Message-Loop ohne Bedarf.
- **Grafischer Schritt-Editor:** Siehe E3.
- **Bindung an das Spielfenster oder Erkennung von Rocket League:** Durch die Nutzerentscheidung ausgeschlossen.
- **Fertige Tastatur-, AHK- oder reWASD-Makros übersetzen:** Es gibt keine auffindbaren Vorlagen mit ms-Timings (Scout und eigene Suche). Die Tick-Daten aus Bots und Trainer sind besser belegt.

## Recherche: Quellen und Lücken

**Assist/Capture**
- SDL `src/joystick/hidapi/SDL_hidapi_stadia.c`: https://raw.githubusercontent.com/libsdl-org/SDL/main/src/joystick/hidapi/SDL_hidapi_stadia.c
- Chrome-WebHID-Artikel: https://developer.chrome.com/blog/talking-to-the-stadia-controller-with-webhid
- Unity-Layout-Gist: https://gist.github.com/sim2kid/0fdf296e9654bbc0267ea530642d7fa9
- Hackaday: https://hackaday.com/2023/02/13/stadia-controllers-two-extra-buttons-get-seen-with-webhid

**Speedflip**
- `tynidev/SpeedFlipTrainer` (GPL-3.0), Dateien `SpeedFlipTrainer/BotAttempt.cpp` (Become26Bot/Become45Bot) und `SpeedFlipTrainer/SpeedFlipTrainer.h` (optimaler Winkel ±30°, Cancel < 13 Ticks, erster Sprung 40-90 Ticks nach Start): https://github.com/tynidev/SpeedFlipTrainer
- Plugin-Seite: https://bakkesplugins.com/plugins/view/286

**Physik**
- RLBot-Wiki Jumping-Physics (120 Hz, Halten ≤ 0,2 s, mindestens 3 Ticks Bonus, zweiter Sprung 1,25-1,45 s): https://github.com/RLBot/RLBot/wiki/Jumping-Physics
- RLBot-Wiki Useful-Game-Values: https://github.com/RLBot/RLBot/wiki/Useful-Game-Values

**Fast Aerial**
- `VirxEC/VirxERLU`, Datei `util/routines.py`: https://github.com/VirxEC/VirxERLU

**Half Flip**
- `ViliamVadocz/Otter`, Datei `src/move/half_flip.py`: https://github.com/ViliamVadocz/Otter
- `atalantus/IAmHuman`, Datei `states/half_flip.py`: https://github.com/atalantus/IAmHuman
- `Darxeal/BotimusPrime`, Datei `maneuvers/jumps/half_flip.py`: https://github.com/Darxeal/BotimusPrime

**Guides (nur qualitativ)**
- https://upcomer.com/how-to-perform-the-speed-flip-in-rocket-league/
- https://www.thespike.gg/rocket-league/beginner-guides/how-to-half-flip
- https://www.thespike.gg/rocket-league/beginner-guides/how-to-fast-aerial
- https://www.thespike.gg/rocket-league/beginner-guides/how-to-speed-flip
- https://dignitas.gg/articles/mastering-speed-flips-with-joreuz

**Lücken**
- keine Tastatur- oder AHK-Makros mit ms-Werten gefunden;
- die Standardbelegung von RL und die Standard-Dodge-Deadzone sind nicht offiziell belegt (A1);
- das Bluetooth-Layout von Assist/Capture ist unbelegt (H1);
- die Report-Rate des Stadia-Controllers ist unbekannt;
- die Wirkung asynchroner Eingaben auf die 120-Hz-Physik ist nicht gemessen (H3);
- die Werte der Half-Flip-Bots streuen (Cancel 0,2-0,4 s nach Start); gewählt ist der Mittelweg, deshalb ist Feinjustierung nötig.

## Folgepunkte (vorbestehend, nicht im Umfang)

- **F1:** Selbst-Deadlock-Risiko in `refresh_devices` (main.c:221-245 → stadia.c:212 → main.c:177).
- **F2:** `WaitForMultipleObjects` auf ein uninitialisiertes Array (stadia.c:189-192).
- **F3:** Vorrangfehler (stadia.c:128).
- **F4:** Einzelinstanz-Mutex ohne Prüfung (tray.c:140).
- **F5:** Callback-Variablen im Header definiert (stadia.h:71-72).
- **F6:** `stadia-tester` wird nur für x86 gebaut (Build.ps1:143).
- **F7:** Veraltete Actions in main.yml.
