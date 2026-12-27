# AudioSwitch
Lightweight Windows tray utility that switches the default audio output device with one global hotkey.
<p align="center">
  <img width="1280" height="640" alt="AS" src="https://github.com/user-attachments/assets/d435e4ea-b6cf-49d5-970f-235e1a9905a4" />
</p>

## Features

* **One-Key Switching:** Cycle through selected playback devices using a single global shortcut (default: `RCtrl + '`).
* **Layout-Independent:** Uses physical hardware scan codes (`WH_KEYBOARD_LL`), so the hotkey works reliably regardless of your active keyboard layout. Distinguishes between Left and Right `Ctrl`.
* **Device Filtering:** Choose exactly which active output devices participate in the rotation via a clean, collapsible list in Settings.
* **Non-Intrusive OSD:** Displays a sleek, dark monochrome toast notification in the top-left corner upon switching — completely click-through and focus-safe.
* **Pure Native & Tiny:** Written in pure C++ (Win32 API + Core Audio COM) with zero external dependencies. Single standalone `.exe` under 200 KB.

## Usage

1. Download the latest `AudioSwitch.exe` from the [Releases](../../releases) page and run it.
2. Press **`RCtrl + '`** (Right Ctrl + Apostrophe) to switch to the next audio output device.
3. **Right-click** or **double-click** the system tray icon to open **Settings**, where you can:
   * Record a custom global hotkey.
   * Toggle (`+` / `✓`) which active output devices are included in the switching pool.
