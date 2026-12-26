# ghub-lite — Hinweise für Claude Code

Schlanker Win32-Ersatz für Logitech G HUB: DPI und Signalrate der Maus, G-Tasten der
Tastatur. Fachliche Beschreibung steht im `README.md` (deutsch: `README.de.md`) — hier
steht nur, was beim Arbeiten am Code hilft.

## Harte Vorgaben

* **Ein einziges Binary**, keine Abhängigkeit außer System-DLLs. Statische CRT. Wer eine
  Bibliothek hinzufügen will, muss das begründen — `dumpbin /dependents` ist der Prüfstein.
* **Reines Win32**, kein Framework, kein Direct3D/Direct2D. Die Oberfläche ist GDI plus
  System-Controls; selbst gezeichnet sind nur der Schieberegler und im Setup Seitenleiste,
  Fortschrittsbalken und Knopfflächen.
* **Quellsprache ist Englisch**: Kommentare, Bezeichner, Skripte, Workflow und die Texte im
  Code. Kommentare erklären das *Warum*, nicht das Was.
* **Sichtbare Texte immer über `tr(L"English text")`** und im selben Zug in jeden Katalog
  `src/i18n/lang_*.cpp` eintragen, `tools/check_translations.ps1` prüft das (auch in der CI).
  Texte, die über eine Variable laufen, mit `mark()` kennzeichnen. Nichts Übersetztes im
  Schnappschuss des Managers ablegen, was länger lebt als eine Statusmeldung — die Sprache ist
  im laufenden Betrieb umschaltbar.
* `/W4 /permissive-` muss warnungsfrei bleiben.

## Bauen und Starten

```
cmake --preset msvc-release
cmake --build --preset msvc-release
```

CMake liegt unter
`C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`
und ist nicht im PATH.

**Für den Alltagsbetrieb installieren**, nicht aus dem Build-Verzeichnis starten:

```
build\msvc-release\Release\ghub-lite-setup.exe /quiet
```

Installiert pro Benutzer nach `%LOCALAPPDATA%\Programs\ghub-lite` (ohne Adminrechte),
legt Startmenü-Eintrag und „Apps & Features“-Eintrag an und biegt einen vorhandenen
Autostart auf den installierten Pfad um. Eine laufende Instanz wird vorher über `IDM_EXIT`
sauber beendet und danach mit `--tray` neu gestartet. Ohne `/quiet` kommt der Assistent.
Entfernen: `uninstall.exe /uninstall [/quiet]` im Installationsordner; `settings.ini`
bleibt. Das Setup trägt die Release-Exe als Ressource in sich (`build/.../payload/`) — ein
Debug-Build überschreibt diese Nutzlast.

**Versionsnummer** steht ausschließlich in `CMakeLists.txt` (`project(... VERSION x.y.z)`).
CMake erzeugt daraus `build/<preset>/generated/version.h` (für Code und `.rc`) und die
Manifeste aus `res/*.manifest.in` — dort nichts von Hand eintragen. Sie erscheint im
Fenstertitel, in den Dateieigenschaften, in „Apps & Features“ und in `hidpp_dump`.

Nicht `cmake-build-relwithdebinfo` nehmen (1,33 MB gegen 370 KB). Es gibt eine
Einzelinstanz-Sperre: ein zweiter Start holt das vorhandene Fenster nach vorn und beendet
sich. Läuft die installierte Instanz, schlägt das Linken der Build-Exe **nicht** mehr fehl
(anderer Pfad) — beim Test aus dem Build-Verzeichnis greift aber die Einzelinstanz-Sperre.

**PowerShell-Falle:** `Start-Process -Wait` wartet auf den ganzen Prozessbaum — beim Setup
also auch auf das neu gestartete ghub-lite. Stattdessen `-PassThru` und `WaitForExit()`.
Und `$null` als String-Argument an P/Invoke wird zu `""`: `FindWindowW("GhubLiteMain", $null)`
findet nichts, als zweiten Parameter `IntPtr` deklarieren und `[IntPtr]::Zero` übergeben.

**DLL-Suche im Setup:** es läuft aus dem Download-Ordner, eine dort liegende `dwmapi.dll`
würde sonst geladen. `/DEPENDENTLOADFLAG:0x800` in `CMakeLists.txt` und
`SetDefaultDllDirectories` in `setup.cpp` beschränken die Suche auf System32 — nicht entfernen.

## Release

Ein gepushter Tag `vX.Y.Z` löst `.github/workflows/build.yml` aus: bauen, Setup samt
SHA256-Prüfsumme an ein GitHub-Release hängen. Vorher die Version in `CMakeLists.txt` erhöhen
und committen — passt der Tag nicht dazu, bricht der Lauf ab. Pushes auf `master` und Pull
Requests bauen nur, das Setup liegt dann als Artefakt am Lauf.

Der Runner ist fest `windows-2022`, weil das Preset den Generator „Visual Studio 17 2022“
verlangt; `windows-latest` bringt VS 2026 mit. Generator und Runner nur gemeinsam ändern.

## Aufbau

```
src/hidpp/    Protokoll und Geraeteverwaltung, keine UI-Abhaengigkeit
src/ui/       Fenster, Panels, Dark Mode
src/app/      Einstiegspunkt, Einstellungen, Tastenkombinationen senden, ipc.h
src/i18n/     tr() und je Sprache ein Katalog; Anleitung fuer neue Sprachen in i18n.h
src/setup/    ghub-lite-setup -- Installer pro Benutzer, bettet ghub-lite.exe ein.
              engine = was getan wird (auch fuer /quiet), wizard = das Fenster
tools/        hidpp_dump -- Konsolen-Probe, benutzt dieselbe hidpp-Schicht;
              check_translations.ps1
```

Drei Threads: der UI-Thread, ein **Worker** im `Manager` (alle Geräte-E/A) und pro
offenem Kanal ein **Verteiler-Thread** in `Channel`, der dauerhaft liest und Antworten von
unaufgeforderten Meldungen trennt. Die UI besitzt keine Geräte-Handles und blockiert nie.

## Gemessenes Protokollwissen

Nicht aus Dokumentation, sondern an dieser Hardware erhoben. Referenzausgaben liegen in
`docs/devlog/`.

| | |
|---|---|
| Maus G502 X PLUS | Empfänger `PID_C53A`, Usage-Page `0xFF00`, Geräteindex 1, Features `0x2201` v2 + `0x8060` v0 |
| Maus G309 LIGHTSPEED | Empfänger `PID_C547`, Usage-Page `0xFF00`, Geräteindex 1, Features `0x2202` v0 + `0x8061` v0, 6 Tasten |
| Tastatur G815 | direkt USB `PID_C33F`, Usage-Page **`0xFF43`**, Geräteindex `0xFF`, `0x8010` GKeys v0 mit 5 Tasten |

Usage-Nummern unterscheiden sich je Gerät, **Reportlängen nicht** (7/20/64 Byte). Deshalb
sortiert `find_endpoints()` nach Länge — niemals nach Usage.

**Steckplatz-Antworten** beim Abklopfen von `0xFF` und `1…6`:
`8F 09` = schläft · `8F 08` = leer, an `PID_C547` auch: Maus ausgeschaltet (deshalb fragt `recheck_empty_slots()` nach) · `8F 01` = der Empfänger selbst ·
`FF 0A` = nicht unterstützt (Direktanschluss hat keine Funkplätze) · Timeout = da, funkt
aber nicht.

**Tasten im Host-Modus (`0x8110` MouseButtonSpy, G502 X PLUS):** 11 Tasten, Mapping nach
dem Aufwachen = Identität (`01 02 … 0B`), also physische Position n → HID-Taste n. Windows
wertet nur HID 1–5 aus. **Vorwärts sitzt auf Position 6, Zurück auf 4** (per
`hidpp_dump --spy` gemessen) — im Host-Modus ist Vorwärts deshalb tot, bis ghub-lite 5 und 6
tauscht (`feat_buttons.cpp`, Tabelle nach modelId `4099`/`C095`). Die Firmware verwirft das
Mapping beim Einschlafen; der Manager prüft es bei jedem Tick. fn4 mit zu kurzer Tabelle
schaltet Tasten ab (0 = aus) — nie ein leeres Mapping senden.

**G309, `0x2202` und `0x8061`:** `0x2202` fn2(Sensor, Richtung, Seite) spiegelt alle drei Parameter,
die DPI-Liste beginnt also erst bei `param[3]`. `0x8061`: fn1 = Ratenliste, fn2(Verbindung) = aktuelle
Rate, fn3 = setzen. fn2 ohne `1` für Funk liefert den Kabelwert, immer 1000 Hz.

**G-Tasten-Meldung:** `11 FF <featIdx> 00 <Maske…>` — Event 0, swId 0, Bit 0 = G1
aufsteigend, Loslassen als Null-Maske. Voller Zustand bei jeder Änderung.

## Fallen, die schon Zeit gekostet haben

1. **`Device::feature()` darf ein fehlgeschlagenes `getFeature` nicht als „Feature nicht
   vorhanden" merken.** Ein aufwachendes Funkgerät lässt Abfragen ins Leere laufen; wer das
   cacht, hält die Maus für den Rest der Laufzeit für ein Gerät ohne DPI.
2. **Nur eine *Antwort* darf gecacht werden.** Timeout heißt „gerade nicht zu erfahren".
   `has()` ist in beiden Fällen `false`; ob das Gerät geantwortet hat, sagt `feature_known()`.
3. **Einmal-Lesen braucht Selbstheilung.** `load_details()` wird nur beim Verbinden
   gerufen; `details_complete` sorgt dafür, dass ein unvollständiger Durchlauf wiederholt
   wird. Ohne das bleibt z. B. die Ratenliste dauerhaft leer.
4. **`Manager::set_desired()` ersetzt den ganzen Wunschzustand** und ist ausschließlich
   für `prime_desired()` beim Start da. `set_dpi`/`set_rate`/`set_gkey_active` tragen ihre
   Werte selbst ein — wer daneben `set_desired` ruft, überschreibt Dinge, die nur der
   Manager kennt (etwa einen erzwungenen Host-Modus).
5. **Onboard- gegen Host-Modus:** im Onboard-Modus lehnt das Gerät `setReportRate` mit
   `0x02` ab, DPI geht weiterhin — außer bei der G309, die auch DPI ablehnt (`0x05`). ghub-lite schaltet nur bei Bedarf um und nimmt es beim
   Beenden zurück.
6. **`Stop-Process -Force` umgeht den Aufräumpfad.** Dann bleiben Host-Modus und
   G-Tasten-Software-Modus stehen. Zum Beenden `WM_COMMAND` mit `IDM_SHOW`/`IDM_EXIT`
   (201) posten oder das Tray-Menü benutzen.

## Testen am Gerät

`hidpp_dump.exe` ruft von sich aus nur Getter auf; gesetzt wird ausschließlich über die
Schalter.

```
hidpp_dump                       Endpunkte, Steckplätze, Feature-Tabelle, Rohantworten
hidpp_dump --manager             Selbsttest der Schicht, die auch die GUI benutzt
hidpp_dump --slot 1              nur ein Geräteindex
hidpp_dump --set-dpi 1600
hidpp_dump --set-rate 500
hidpp_dump --listen 30           G-Tasten mitschreiben
hidpp_dump --spy 25 1            Maustasten-Positionen (0x8110) mitschreiben, Mapping bleibt
hidpp_dump --set-mode onboard 1  definierte Ausgangslage herstellen
hidpp_dump --host-test 500 1     Moduswechsel messen, Zustand wiederherstellen
```

**Die Maus schläft ständig.** Ein schlafendes Gerät antwortet schnell *ablehnend*, nicht
gar nicht — wer das nicht unterscheidet, hält funktionierenden Code für kaputt. Vor jeder
Messung den Zustand mit `--manager` festhalten, sonst sind Vorher/Nachher-Vergleiche
wertlos.

### Fenster von außen prüfen

* `Get-Process.MainWindowHandle` ist **0**, solange das Fenster im Infobereich liegt —
  über `EnumWindows` und die Klasse `GhubLiteMain` suchen.
* `GetWindowText` liest **Edit-Controls prozessübergreifend nicht** aus (Statics und
  Buttons schon). Für den echten Zustand einen Screenshot machen.
* PowerShell ist DPI-unaware: vor `GetWindowRect`/`PrintWindow` einmal
  `SetThreadDpiAwarenessContext(-4)` aufrufen, sonst wirkt jedes korrekte Layout
  abgeschnitten.

* **Signalrate messen** nur per `WH_MOUSE_LL`: Raw Input an ein Hintergrundfenster drosselt
  Windows 11 auf 125 Hz, dann sieht jede Rate nach 8 ms aus.

## Bewusst nicht enthalten

Onboard-Profilspeicher schreiben, RGB, Makros, M1/M2/M3-Bänke, andere G-Tasten-Aktionen als
Tastenkombinationen. Das sind Produktentscheidungen des Nutzers, keine offenen Aufgaben —
nicht ungefragt einbauen.
