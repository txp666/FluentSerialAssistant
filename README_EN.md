<div align="center">
  <img src="logo.png" alt="Fluent Serial Assistant logo" width="96" height="96">
  <h1>Fluent Serial Assistant</h1>
  <p>A cross-platform serial debugging tool built with C++17, Qt 6 Widgets, and FluentQtWidgets.</p>
  <p>
    <a href="https://github.com/txp666/FluentSerialAssistant/releases/latest"><img src="https://img.shields.io/github/v/release/txp666/FluentSerialAssistant" alt="Latest release"></a>
    <a href="LICENSE"><img src="https://img.shields.io/github/license/txp666/FluentSerialAssistant" alt="License"></a>
    <img src="https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20%7C%20Linux-0a7aca" alt="Platforms">
  </p>
  <p>
    English · <a href="README.md">简体中文</a> ·
    <a href="https://serial.modusignal.cn/?lang=en">Website</a> ·
    <a href="https://serial.modusignal.cn/guide/?lang=en">Guide</a> ·
    <a href="https://github.com/txp666/FluentSerialAssistant/releases/latest">Download</a> ·
    <a href="CHANGELOG.md">Changelog</a> ·
    <a href="CONTRIBUTING.md">Contributing</a> ·
    <a href="CODE_SIGNING_POLICY.md">Code signing policy</a>
  </p>
</div>

Fluent Serial Assistant is a modern Fluent-style serial terminal for Windows, macOS, and Linux. It covers the everyday debugging workflow: connecting, sending and receiving, viewing, protocol parsing, plotting, automation, and export.

## Preview

<p align="center">
  <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/show-en-dark.gif"><img src="docs/images/show-en-light.gif" alt="Fluent Serial Assistant in use" width="860"></picture>
</p>

<table>
  <tr>
    <td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/main-window-en-dark.png"><img src="docs/images/main-window-en-light.png" alt="Terminal workspace"></picture><p align="center">Terminal workspace with tabbed sessions, log coloring, and traffic statistics</p></td>
    <td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/plot-window-en-dark.png"><img src="docs/images/plot-window-en-light.png" alt="Plot window"></picture><p align="center">Plot window that extracts fields by protocol and plots them live</p></td>
  </tr>
  <tr>
    <td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/protocol-editor-en-dark.png"><img src="docs/images/protocol-editor-en-light.png" alt="Frame protocol editor"></picture><p align="center">Frame protocol editor showing byte layout, fields, and checksum</p></td>
    <td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/data-table-en-dark.png"><img src="docs/images/data-table-en-light.png" alt="Frame table"></picture><p align="center">Frame table with HEX, text, and checksum results</p></td>
  </tr>
  <tr>
    <td colspan="2"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/protocol-analysis-en-dark.png"><img src="docs/images/protocol-analysis-en-light.png" alt="Protocol analysis: live fields from three device addresses and their curves on one chart"></picture><p align="center">Protocol analysis: live fields from three device addresses and their curves on one chart</p></td>
  </tr>
</table>

The app supports Simplified Chinese and English, switchable in Settings or from the title bar.

## Download

Download the package for your platform from [Releases](https://github.com/txp666/FluentSerialAssistant/releases/latest). Every package comes with a `.sha256` checksum file.

| Platform | Package | Notes |
| --- | --- | --- |
| Windows x64 | `FluentSerialAssistant-X.Y.Z-windows-x64-setup.exe` | Installer; needs administrator rights and installs to Program Files by default |
| macOS (Apple silicon and Intel) | `FluentSerialAssistant-X.Y.Z-macos-universal.dmg` | Open it and drag the app to the Applications folder |
| Linux x64 / arm64 | `FluentSerialAssistant-X.Y.Z-linux-{x64,arm64}.deb` | `sudo apt install ./FluentSerialAssistant-X.Y.Z-linux-x64.deb` |

The macOS build is not notarized by Apple. If macOS blocks it on first launch, click **Open Anyway** in **System Settings → Privacy & Security**. Later updates install from inside the app; see [In-app updates](#in-app-updates).

## Features

### Connecting and sending

- Serial-port discovery with port name, description, vendor, VID/PID, and serial number; low-frequency USB hotplug auto-enumeration, common and extended baud rates, online baud-rate switching while connected, data bits, parity, stop bits, flow control, pre-connect RTS/DTR, plus a collapsible CTS/DSR/DCD/RI pin monitor and 100 ms Reset/Break pulse controls.
- Automatic reconnect on unexpected disconnects with a persistent status bar showing the latest error summary and a cancel button.
- Text or HEX sending with None, CR, LF, or CRLF line endings; separate UTF-8, GBK, ASCII, and Latin-1 encodings for receiving and sending.
- Loop sending at millisecond intervals, the last 20 unique sends in history, and chunked file sending with configurable chunk size and interval (blocking concurrent writes while active).
- Multi-tab workspaces: persistent tab order, custom aliases, and per-tab session configs, with live connection status dots, right-click tab menus, and active-session close confirmation guards.
- Built-in virtual serial pair: once enabled, two sessions can connect to `VIRTUAL-A` and `VIRTUAL-B` without drivers, with deterministic fault injection (chunk fragmentation, delivery delay, write coalescing, and periodic bit-flip).

### Viewing and analysis

- Text, HEX, and mixed terminal display with timestamps, smart history-review pause with a jump-to-latest pill, snapshot freeze on pause, ANSI 16/256/RGB color logs with `\r`/`\b` overwrite and visible control characters, custom TX color, a 64 MiB memory budget with 32 KiB soft continuation, and live totals, rates, and connection time.
- Frame splitting by receive interval, header, trailer, or fixed length.
- Terminal search by keyword or regular expression, with case sensitivity, highlighted matches, and RX/TX filtering.
- Content coloring with ESP-IDF, log level, success/failure, and AT response presets, plus your own keyword or regex rules.
- Plot windows: open several independent windows for numbers, delimited values, key-value pairs, JSON, VOFA+ `JustFloat`, line-buffered text, or binary fields, with hardware device timestamp/sample-counter X-axis support; A/B dual cursors (`Δt`, `1/Δt`, `ΔY`), interval `Min/Max/Avg/Pk-Pk` statistics, CSV and PNG export, 3-way reverse jump to terminal and frame table, continuous background capture when minimized, and per-channel scale, offset, and visibility controls.
- Frame table & Frame Inspector: inspect time, direction, source, length, HEX, text, and checksums with sorting, filtering, Fluent `RoundMenu` actions, and terminal jump; includes a Wireshark-style Frame Inspector separating whole-frame vs. protocol checksums, field-to-HEX byte highlighting, and previous/pinned frame byte & bit XOR diffs.

### Protocols and tools

- Frame protocol templates: supports both binary frames and Text/NMEA `*XX` frames; define header, length, command, payload, checksum, tail, and hardware timestamp field/unit in a visual editor and test against samples or the latest received frame. Once enabled, received records show the command and checksum status.
- Protocol analysis window: define payload fields and a device address in each template, view live values, and check fields to compare devices and templates on one chart with dual cursors, 3-way reverse jump, and CSV/PNG export.
- Pre/Post-Trigger anomaly snapshots: 6 trigger modes (protocol error, text contains, regex match, HEX contains, protocol field out-of-range, and receive idle timeout) that auto-freeze views, drop `⚡` plot markers, and save `.fsacap` pre/post-window snapshots.
- Checksums: CRC16-Modbus, CRC16-CCITT, CRC32, LRC, XOR, and SUM8, calculated by hand or added when sending. Bytes at the start and end (such as a header or tail) can be skipped; the checksum goes in front of the skipped end bytes and the line ending.
- Modbus RTU: build common read and write requests with CRC and summarize responses.

### Automation

- Saved packets with groups, notes, enable/disable, draft-protecting single-click preview, double-click immediate send, `Ctrl+1..Ctrl+9` quick-send shortcuts, async inter-packet batch delay, 100-item cap protection, ordering, and JSON import/export.
- Macros with multiple steps, delays, expected text or HEX responses, loops, stop on failure, and CSV result export.
- Auto-replies matched by text, HEX, or regular expression, sent immediately or after a delay and labeled in the records.
- A JavaScript runner with a controlled `serial` API for sending, reading records, `serial.waitFor(...)` condition waits, and logging.
- AI control (MCP 2.0): async non-blocking local IPC, CLI, and 24 MCP tools reusing the active GUI session with incremental cursors, `serial_wait_for`, `macro_run`, trigger/capture control, and `virtual_set_faults`; see [AI, CLI, and MCP control](#ai-cli-and-mcp-control).

### Logging, capture replay, and export

- Export session records as TXT, CSV, or BIN.
- `.fsacap` session capture and timeline replay: record and export sessions, replay at `0.1×–10×` speed, step, instant-load, or scrub, and automatically re-parse loaded captures when editing protocol templates.
- Non-blocking `AsyncFileWriter` automatic TXT, CSV, or BIN logs named with the time, port, and baud rate, rolled over by file size.
- Save raw received data asynchronously to a file.

### Appearance and settings

- Light, dark, or system theme with an accent color; UI font, monospace terminal font, font size, and custom font import.
- Mica effect on Windows 11.
- Simplified Chinese and English, switchable without restarting.
- Restores the last serial settings, send text, packets, macros, auto-reply rules, and file-send settings, with optional connection at startup; side cards remember whether they are collapsed.
- Settings are stored in the standard per-user configuration directory and never in the Windows registry; settings from older installations are migrated automatically.

## Getting started

For the full 10-chapter hands-on manual (zero-hardware loopback lab, protocol templates, dual-cursor waveform measurement, anomaly snapshots, and MCP client configs), see the [User Guide](https://serial.modusignal.cn/guide/?lang=en).

1. Choose a port, set the baud rate, data bits, parity, stop bits, and flow control, and click **Connect**.
2. Watch traffic in the terminal; turn on timestamps, frame splitting, or HEX display as needed.
3. Type text or HEX in the send area, pick a line ending and encoding, and send; checksums and loop sending are optional.
4. Click the plot icon in the terminal toolbar and confirm the parser settings to open a plot window. If the current protocol template defines data fields, its template and fields are filled in automatically.
5. Under **Protocol Template** on the left, click **Edit protocol** to define the frame format and payload fields, save, then check **Enable** to open the data and plot analysis window.
6. Automate repeated steps with packets, macros, auto-replies, or scripts.
7. The broom button at the left of the terminal toolbar clears the terminal and the traffic counters; export records as TXT, CSV, or BIN.

### Protocol analysis window

1. In **Edit protocol**, add data fields with the 1 / 2 / 4 / 8 B or Float32 / Float64 buttons. Fields are ordered by frame position, with type, frame bytes, raw HEX, parsed value, and status on the same row. Select a row to edit its name, payload offset, type, byte order, scale, and add value in the fixed property panel on the right. **Template settings** stays visible on the right, with template selection, creation, save, and delete actions together. Use the field selector below it to configure the header, length, address, command, checksum, or tail.
   Drag data rows up or down to reorder fields and update their payload offsets. Values use `raw × scale + add`; save to apply. The byte map stays visible, with matching color swatches and HEX cell backgrounds in the field list. Selecting a byte or row opens its properties. Creating a template, selecting a template without a saved sample, or editing its configuration automatically generates enough payload bytes and recalculates length and checksum. You can also paste HEX or use **Latest received frame** to inspect actual data; these samples retain their original bytes when names, scaling, or other settings change. Clear the sample and continue editing to resume generation. Incomplete samples report the missing byte count.
2. For a bus with multiple devices, set the address size and its byte offset in the whole frame. Data is grouped by the address's HEX bytes. Choose **No device address grouping** to combine frames from a template. Each template supports 32 payload fields; without definitions, payload bytes appear as CH1, CH2, and so on.
3. Check **Enable** in the sidebar to open analysis with the current template. Use **Data and plot analysis** to reopen the window with the same protocol and curve choices. Check additional templates in the window to parse several frame formats.
4. The list shows device addresses, fields, and current values. When multiple templates are checked, it also shows each template name. Hover over a value to see when it was updated, or widen the panel to show the time column. Check **Plot** to draw fields on a shared time axis in seconds. Use **Data panel** to hide or show the left panel. Capture continues and the chart shows a legend when the panel is hidden. The window displays up to 256 fields and 32 curves at a time, retaining the latest 12,000 points per curve. Curve choices survive closing the window and restarting the app.
5. Pausing, hiding, or closing the window stops capture; minimizing pauses UI repainting while continuing background capture so the complete waveform appears when restored. Clearing keeps fields and curve choices; changing enabled templates or saving template changes clears history. Frames with invalid checksums do not update values; missing fields show “—”. Length fields or a fixed payload length let analysis reassemble raw serial reads; configure receive framing first for templates without length information. Within a completed receive block, incomplete length candidates are skipped so later frames can be decoded. Raw streams continue waiting for the declared length, preserving headers that occur inside payloads.

### Plot windows

- Every confirmation opens a new window, so several fields can be plotted side by side. The button at the top left shows the current protocol and opens the parser settings.
- Preview a text or HEX sample before plotting. Binary fields take a type, byte offset, byte order, scale, and offset, read from the whole frame or from the payload of a protocol template.
- **Create plot** in the protocol editor carries over its current template, fields, and sample. The terminal toolbar also uses the current template when it has data fields. Template plots share field definitions, frame assembly, and checksum validation, with separate curves for each device address. **Edit protocol** returns to the same editor. Saving the same named template updates linked plots and clears their old data before sampling resumes.
- Click **Channel data** in the toolbar to show or hide the right panel. Hiding it gives the chart the full width while data and channel settings are retained. The list shows each channel's color and latest value; use the checkboxes to show or hide curves, and drag the divider to resize the list.
- **Channel settings** is collapsed by default; click it to expand or hide it independently. Select a channel to adjust its scale and offset using `displayed = parsed × scale + offset`. Changes apply to retained curves, incoming data, and CSV exports. Parsed values are kept, so **Reset selected channel** restores them. Binary fields apply their parser scale and add value before these channel adjustments.
- Channel settings belong to each window and are kept by channel name when data is cleared. Changing the parser configuration or payload template resets them; closing the window discards them.
- A window plots only data received while it is open; minimized windows continue capturing samples in the background and show the complete waveform when restored, while hidden or closed windows are not backfilled. A plot shows up to 32 channels.

### Built-in virtual serial pair

1. Open **Settings** and enable **Built-in virtual serial pair**.
2. Connect one session to `VIRTUAL-A` and another to `VIRTUAL-B`; refresh the port list if needed.
3. Data sent from either end arrives at the other, which also works with auto-reply rules for request and response tests.

The pair exists only inside one running app and does not affect physical ports. It forwards bytes as they are, without simulating baud rate or flow control; data sent while the other end is disconnected is dropped.

### In-app updates

1. The app checks for updates at startup and stays quiet when there is nothing new or no network. **Settings → App Updates** checks on demand.
2. A new version first shows its number and its release notes in the interface language; downloading starts only after **Download and install**.
3. Downloads use four parallel connections, show progress, and can be cancelled; servers without range support fall back to one connection.
4. After the size and SHA-256 check, the installer takes over, asking for permission if needed; the app saves its settings, quits, and reopens automatically once installation finishes.

## AI, CLI, and MCP control

While the app runs, `fluentserial-cli` and `fluentserial-mcp` control the active GUI session. The GUI stays the only user of the serial port; the CLI and MCP server reach it through user-private local IPC and reuse its connection, protocol parsing, records, and plot windows.

```bash
fluentserial-cli ports
fluentserial-cli status
fluentserial-cli send-hex --hex "01 03 00 00 00 02 C4 0B"
fluentserial-cli records --direction rx --limit 20
fluentserial-cli plot --plot-protocol keyValue --plot-field "free sram" --clear
```

Use the CLI and MCP server from the same version as the app. See [AI control, CLI, and MCP](docs/ai-control.md) for the architecture, MCP client setup, all tools, and the IPC contract.

## Building from source

### Getting the source

The project includes `FluentQtWidgets` as a Git submodule:

```bash
git clone --recursive https://github.com/txp666/FluentSerialAssistant.git
cd FluentSerialAssistant
```

For an existing clone without submodules:

```bash
git submodule update --init --recursive
```

### Requirements

- CMake 3.21+ and Ninja
- Qt 6.12 with the Widgets, SerialPort, Svg, Network, Qml, and Core5Compat modules (select Qt Serial Port and Qt 5 Compatibility Module in the Qt installer), the `QT_VERSION` of the release workflow `.github/workflows/release.yml`
- On Linux, also `libgl1-mesa-dev`, `libxcb-cursor0`, and `libxkbcommon-x11-0`

### Windows (MinGW)

`CMakePresets.json` expects `C:/Qt/6.12.1/mingw_64` and `C:/Qt/Tools/mingw1310_64`; adjust the presets if yours differ.

```powershell
cmake --preset mingw-release
cmake --build --preset mingw-release --parallel
.\build\mingw-release\FluentSerialAssistant.exe
```

Use the `mingw-debug` preset for a debug build. If linking reports `cannot open output file FluentSerialAssistant.exe: Permission denied`, the previous build is usually still running.

### macOS and Linux

```bash
pip install aqtinstall
aqt install-qt mac desktop 6.12.1 clang_64 -O ~/Qt -m qtserialport qt5compat
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel
```

The example installs Qt with [aqtinstall](https://github.com/miurahr/aqtinstall) on macOS; on Linux, use `linux desktop 6.12.1 linux_gcc_64`. CMake uses the newest Qt 6.12 or later from the default folder of the Qt installer or aqtinstall (`~/Qt`, `C:\Qt`) by itself. For a Qt anywhere else, add `-DCMAKE_PREFIX_PATH=<qt-dir>`.

### Running the tests

```bash
ctest --test-dir build/release --output-on-failure
```

Tests are built with the project by default and run on Qt's offscreen platform, so they need neither a display nor a real serial port.

### VS Code

The repository includes `.vscode/tasks.json`: `Ctrl+Shift+B` / `Cmd+Shift+B` runs the debug build and `F5` builds and starts debugging. Windows reuses the MinGW presets; macOS and Linux build in `build/vscode-debug` or `build/vscode-release`.

## Releasing

GitHub Actions runs only when a GitHub Release is published.

1. Update the version in `CMakeLists.txt`, `CHANGELOG.md`, and `docs/release-notes/vX.Y.Z.md`, and push them to main.
   The release notes start with their text, without a level-1 heading (the release page and the in-app update dialog already show the version). Chinese comes first and English follows a `## English` line; the app shows only the part in the interface language.
2. Publish a GitHub Release with `vX.Y.Z` as both tag and title.
3. The workflow first marks the release as a prerelease, then runs the tests and builds the packages on all three platforms, and starts the app from the macOS package once on an Intel Mac. Once everything is verified and uploaded, it becomes a full release and is marked as the latest. If a build fails, it stays a prerelease and in-app updates never see it.

The assets are the Windows x64 installer, the universal macOS DMG (Apple silicon and Intel in one app), the Linux x64/arm64 DEB packages, and a `.sha256` file for each. The same DMG is also published as `macos-arm64.dmg`, the only name that in-app updates of 0.1.24 and earlier look for. Windows releases support free open-source Authenticode signing from SignPath Foundation: once configured, `FluentSerialAssistant.exe` is signed first, then the installer is built and signed. See the [SignPath setup guide](docs/signing/SIGNPATH_SETUP.md).

For local packaging, `scripts/package_release.ps1` builds a portable Windows package; the platform installers come from `scripts/package_windows.ps1`, `scripts/package_unix.sh`, and `scripts/create_deb_package.sh`.

## Repository layout

```text
.
├── .github/workflows/   # Release tests and packaging
├── docs/
│   ├── ai-control.md    # AI, CLI, and MCP control
│   ├── images/          # README screenshots
│   ├── release-notes/   # Release notes for each version
│   └── signing/         # Code signing setup
├── packaging/
│   ├── linux/           # Linux desktop entry
│   └── windows/         # Inno Setup definition and translations
├── scripts/             # Packaging scripts
├── signing/signpath/    # SignPath artifact configurations
├── src/
│   ├── app/control/     # Session control boundary and local IPC
│   ├── app/core/        # Protocols, checksums, plot parsing, encodings, updates, and other shared logic
│   ├── app/resources/   # Qt resources, icons, and translations
│   ├── app/serial/      # Serial port wrapper and the built-in virtual pair
│   ├── app/view/        # Main window, settings, plots, protocol editor, and other UI
│   │   └── workbench/   # Terminal workspace, split by feature: connection, terminal, sending, macros, scripts, and more
│   ├── cli/             # Command-line tool
│   └── mcp/             # MCP stdio server
├── tests/               # Qt Test suites
└── third_party/FluentQtWidgets/
```

## License

This project is licensed under the GNU General Public License v3.0 or later; see [LICENSE](LICENSE). `FluentQtWidgets`, which it depends on, is also GPL-3.0-or-later, so distributing this project or a derivative must follow the GPL's source and redistribution terms.

## Related project

- [FluentQtWidgets](https://github.com/txp666/FluentQtWidgets)

## Code signing policy

Free code signing is provided by [SignPath.io](https://signpath.io/), with a
certificate from [SignPath Foundation](https://signpath.org/), after the
project's open-source application is approved. Team roles, release controls,
signed artifact scope, and the privacy statement are documented in the
[code signing policy](CODE_SIGNING_POLICY.md) and [privacy policy](PRIVACY.md).
