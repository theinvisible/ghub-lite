# ghub-lite

**English** · [Deutsch](README.de.md)

A lean Win32 alternative to Logitech G HUB for the things you actually need all the time:
**DPI resolution** and **report rate** of Logitech mice and the **G-keys** of the G series
keyboards.

A single binary, ~370 KB, no dependencies other than system DLLs, no service. Dark mode
follows the system theme, the language (English, German) follows the Windows display language.

For comparison: G HUB starts an Electron front end plus a permanent service for this — on the
development machine that was five `lghub.exe` plus `lghub_agent`, tray and updater.

## Status

Developed and verified against a **Logitech G502 X PLUS** on a POWERPLAY/LIGHTSPEED receiver
(`VID_046D&PID_C53A`), a **Logitech G309 LIGHTSPEED** on its receiver (`VID_046D&PID_C547`) and
a **Logitech G815** via USB (`VID_046D&PID_C33F`).

| What | How |
|---|---|
| Read/set DPI | HID++ 2.0 feature `0x2201` v2 — verified |
| Read/set report rate | HID++ 2.0 feature `0x8060` v0 — verified |
| Detect G-keys, software mode | feature `0x8010` v0, 5 keys — verified |
| G-key press → send combination | verified — bit 0 = G1, ascending to G5 |
| DPI through `0x2202` | v0, G309 — verified; separate Y values and lift-off distance **not** cross-checked |
| Report rate through `0x8061` | v0, G309 — verified up to 1000 Hz; 2k/4k/8k **not** cross-checked for lack of a device |
| Battery | `0x1004` UnifiedBattery, otherwise `0x1000` |
| Onboard/host mode | `0x8100` fn2 to read, fn1 only as a mode change for report rate and DPI — no write to the profile memory |

## Installing

Download `ghub-lite-setup-x.y.z.exe` from the
[releases page](https://github.com/theinvisible/ghub-lite/releases) and run it. It installs per
user to `%LOCALAPPDATA%\Programs\ghub-lite`, without admin rights; remove it through "Apps &
Features". Your settings are kept. To update, simply run the newer setup.

The setup is not signed, so Windows SmartScreen may warn about it. The SHA256 checksum is next
to the download.

## How it works

Logitech devices speak HID++ 2.0 through vendor-defined HID collections. Which usage page is
used for that **depends on the device** — measured on this hardware:

```
Mouse on receiver   MI_02&COL01/COL02   UP:FF00  U:0001 / U:0002    short + long
Keyboard G815       MI_01&COL04/COL05   UP:FF43  U:0602 / U:0604    long + very long
```

So the usage numbers do not carry over, but the **report lengths** do (7 / 20 / 64 bytes
including the report ID). That is why `find_endpoints()` sorts the collections by length
instead of by usage — otherwise every device would need a special case.

This is the trick on Windows: the actual mouse collection carries the identifier
`HID_DEVICE_SYSTEM_MOUSE` and cannot be opened with write access — the vendor collections can,
without admin rights.

Requests are sent through the long channel only. A **dispatcher thread** permanently reads from
all open collections and sorts every report: if it matches a waiting request, the waiter gets
it, otherwise it goes to the notification handler. The distinction is reliable because replies
carry the swId of their request (`2…15` in turn, so that a late reply does not end up with the
next request) and unsolicited reports carry `swId 0`. Without this continuous operation G-key
presses would be lost, because nobody reads between two requests.

Feature indices **depend on the device** and are resolved at run time through `IRoot`
(`0x0000`, always at index 0) and cached. None of this is hard-coded.

## Usage

Window: choose a device, set the DPI with the slider, number field or presets, the report rate
with a radio button. Both take effect immediately.

The icon in the notification area offers the same values as a context menu. *Language* in that
menu changes the language; *Automatic* follows Windows.

### Why only one DPI value and not five steps?

`0x2201 setSensorDpi` sets exactly **one** active resolution. The five steps G HUB shows live
in the onboard profile memory of the mouse, and ghub-lite deliberately does not write there. The
preset buttons are therefore *our* values from `settings.ini`, not device state.

### G-keys

The device list at the top of the window contains mouse **and** keyboard; the area below changes
with the type of device. For the keyboard it shows one row per G-key: current assignment,
*Change*, *Clear*.

*Change* starts the capture — the next key combination is taken over, Escape cancels. During the
capture a `WH_KEYBOARD_LL` hook swallows the keys so that the captured combination does not end
up somewhere in the system on the side. Without the hook, Win combinations and Print Screen
could not be captured at all.

**This does not remap anything in the device.** `0x8010` merely switches the G-keys to software
mode: their key events arrive at ghub-lite as HID++ reports, and ghub-lite then sends the stored
combination through `SendInput`. It follows that:

* **If ghub-lite is not running, the G-keys do nothing.** Hence the check box *Let ghub-lite
  handle the G-keys* and the option *Start at sign-in*.
* On exit the software mode is switched off so that the keys fall back to their onboard
  assignment instead of staying dead.
* It is set again automatically after power-cycling or replugging.

Real remapping would only be possible through the onboard profile (`0x8100`) — see *Not
included*.

### Persistence

The mouse runs in onboard mode; a value that was set does not necessarily survive power-cycling.
ghub-lite therefore remembers the values itself and applies them again:

* at program start
* on `WM_DEVICECHANGE` (receiver plugged in or unplugged)
* as soon as a previously silent device answers again (waking up, radio link restored)

The program has to be running for that — hence the notification area icon and the option *Start
at sign-in* (entry under `HKCU\...\CurrentVersion\Run`, only when clicked).

## Settings

`%APPDATA%\ghub-lite\settings.ini`, editable by hand:

```ini
[app]
minimize_to_tray=1
presets=800,1600,3200,6400      ; preset buttons, up to 8
language=auto                   ; auto, en or de

[device.C4F515BE]               ; key = unit ID from HID++ 0x0003
dpi=3200
rate=1000

[device.30394719]               ; the keyboard
gkeys_active=1
gkey1=Ctrl+Shift+F13            ; stored language-neutral, displayed translated
gkey2=Alt+F4
```

## G HUB

For **DPI and report rate** G HUB does not have to be closed — the writes work alongside it. But
`lghub_agent` polls the same devices and enforces its own values as soon as it thinks something
needs correcting.

For the **G-keys** a closed G HUB is practically a prerequisite: it claims the same software mode
and receives the same key presses, so it would trigger its own actions in parallel.

ghub-lite points out running `lghub*` processes but never ends them on its own.

## Building

```
cmake --preset msvc-release
cmake --build --preset msvc-release
```

Needs VS 2022 (MSVC 14.4x) and the Windows SDK. Static CRT, so that the exe runs without the VC++
redistributable.

### Translating

The source language is English: the code says `tr(L"Exit")`, and every other language is a
catalog in `src/i18n/`. A new language needs

1. a copy of `lang_de.cpp` with the right-hand side translated,
2. a declaration and an entry in the list in `i18n.cpp`,
3. a line in `CMakeLists.txt`.

`tools/check_translations.ps1` reports missing and stale entries; whatever is missing appears in
English.

## Tools

`hidpp_dump.exe` is the console probe the protocol part was developed with:

```
hidpp_dump                      endpoints, slots, feature table, raw replies
hidpp_dump --extended           additionally the getters that are less reliably documented
hidpp_dump --slot 1             only one device index
hidpp_dump --set-dpi 1600       write and read back
hidpp_dump --set-rate 500
hidpp_dump --manager            self-test of the layer the GUI uses as well
hidpp_dump --listen 30          put the G-keys into software mode and log raw reports
```

On its own it only calls getters. It only sets something through the explicit switches. Reference
output is in `docs/devlog/` (in German).

### Slot replies of the receiver

When probing the indices `0xFF` and `1…6` the receiver answers differently, and the difference
matters:

| Reply | Meaning |
|---|---|
| valid ping reply | device present and awake |
| `8F 09` resource error | paired but currently asleep |
| `8F 08` unknown device | slot empty — or, on the receiver of the G309, the mouse is switched off |
| `8F 01` unknown subfunction | the receiver itself at `0xFF` |
| timeout | paired but not transmitting — empty slots answer promptly |

That is why a sleeping mouse does not vanish from the list in ghub-lite but is shown as *not
connected* and picked up automatically when it wakes up.

## Not included

RGB, macros, M1/M2/M3 banks, writing onboard profiles, actions other than key combinations
(starting programs, text snippets), button assignment of the mouse.

Writing onboard profiles (`0x8100`) would be the next sensible step: DPI, report rate and G-key
assignment would then survive without the program running. But it requires reading and writing the
profile memory including backup/restore as a safety net, and it can only do what the firmware can.

## Report rate and onboard mode

Measured on the G502 X PLUS and G815: if the device is in **onboard mode** (`0x8100` fn2 reports
`01`), it rejects `setReportRate` with HID++ error `0x02` — there the report rate belongs to the
profile in the device. **The DPI can be set nonetheless.** The **G309** is stricter and also rejects
the DPI, with error `0x05`. In **host mode** (`02`) both work on all of them.
G HUB switches to host mode when it starts, which is why the rate can be changed with G HUB
running and cannot without it.

ghub-lite solves this itself, but with restraint:

* First the value is set normally. Only if that **fails and the device is in onboard mode** does
  ghub-lite switch to host mode and try again.
* If it still does not work, the mode is reverted immediately — no switching without a benefit.
* A forced host mode ends up as `host_mode=1` in the INI and is re-established at the next start
  before the values are set.
* **On exit ghub-lite switches back to onboard**, so that the device uses its own profile again
  without the program running. The rate (on the G309 also the DPI) then falls back to the profile value — that is intended
  and the price for leaving nothing behind.

So `0x8100` fn1 is the only place that writes to this feature, and it is a pure mode change —
**not** a write to the profile memory. To get rid of the forced host mode, set `host_mode=0` in
the INI.

To check by hand:

```
hidpp_dump --set-mode onboard|host [index]   set the operating mode
hidpp_dump --host-test [Hz] [index]          measure mode change + rate, restore the state
```
