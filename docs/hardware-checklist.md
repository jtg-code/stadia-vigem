# Hardware-Checkliste (nur mit echtem Stadia-Controller)

Diese Punkte lassen sich ohne den echten Controller nicht pruefen (er ist per HidHide verborgen, und eine laufende Instanz haelt ihn). Alles andere ist durch Unit-Tests und den E2E-Test (`tools\dev.cmd x64 RELEASE e2e`, virtuelles Pad) abgedeckt.

Vorbereitung:
- Installierte Instanz beenden. Den Pfad der neuen Exe in der HidHide-Anwendungsliste ergaenzen, sonst sieht sie den Controller nicht.
- Neue Exe starten: `stadia-vigem-x64.exe` (Optionen siehe README).

| Nr. | Pruefung | Erwartung | Bei Abweichung |
|---|---|---|---|
| H1 | `stadia-vigem-x64.exe --debug-reports` starten, dann Assist und Capture einzeln ueber **Bluetooth** und ueber **USB** druecken. | Byte 2 wechselt auf `02` (Assist) bzw. `01` (Capture) und beim Loslassen zurueck. | Gemessene Werte melden. Die Bits sind als Konstanten `STADIA_BUTTON_ASSIST` / `STADIA_BUTTON_CAPTURE` in `libstadia/include/stadia.h` und im Parser anpassbar. Das Bluetooth-Layout ist unverifiziert. |
| H2 | Im Tab "Tasten" Assist (oder Capture) auf eine harmlose Kombi legen, z. B. `Strg+Umschalt+F13`, und in einem Editor oder einem Tastaturtester pruefen. Danach `Win+Alt+Druck` (Game Bar, Aufnahme) testen. | Kombi kommt beim Druecken an und endet beim Loslassen. Die Game-Bar-Kombi loest die Funktion aus. | Fehlerbild und Kombi melden. Win-Kombis koennen vom System abgefangen werden. |
| H3 | Vorlagen (Speedflip links/rechts, Fast Aerial, Half Flip) in Rocket League im Freeplay bzw. mit dem SpeedFlipTrainer testen, Ausloeser z. B. auf eine freie Taste legen, Randomizer 0..2 ms. | Die Manoever gelingen. | Delays im Schritt-Editor feinjustieren. Die Vorlagenwerte stammen aus Bot- und Trainerquellen (tick-genau) und sind unverifiziert. Hinweis zu Easy Anti-Cheat / Nutzungsbedingungen im README beachten. |
| H4 | Controller waehrend einer gehaltenen Assist-/Capture-Kombi trennen (Bluetooth aus bzw. USB ziehen). | Keine haengende Taste: die Tasten der Kombi werden losgelassen. | Fehlerbild melden. |
