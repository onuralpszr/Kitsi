<!--
SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
SPDX-License-Identifier: CC0-1.0
-->

# Kitsi

A native Jitsi Meet client for Plasma, built with Qt6, QML and KDE Frameworks.

Kitsi speaks to Jitsi directly. Signaling is XMPP over a WebSocket and media is ordinary WebRTC
handled by GStreamer, so there is no QtWebEngine, no Electron and no embedded browser anywhere in
the dependency tree.

## Status

Early development. The application currently renders a test pattern through the QML video sink and
does not yet join conferences.

## Building

```
cmake -B build -G Ninja
cmake --build build
```

### Dependencies

* Qt 6.8 or newer: Core, Gui, Widgets, Qml, Quick, QuickControls2, Network, WebSockets
* KDE Frameworks 6.10 or newer: CoreAddons, I18n, Config, Kirigami, Notifications
* GStreamer 1.26 or newer, with these plugins available at runtime:
  `webrtcbin`, `dtls`, `srtp`, `rtpmanager`, `opus`, `vpx`, `webrtcdsp`, `pipewire` and `qml6glsink`

On Fedora the GStreamer side is covered by `gstreamer1-plugins-base`, `gstreamer1-plugins-good`,
`gstreamer1-plugins-good-qt6`, `gstreamer1-plugins-bad-free` and, for building the WebRTC code,
`gstreamer1-plugins-bad-free-devel`.

## Not supported yet

These are known gaps rather than hidden ones:

* Simulcast and SVC when sending video
* Screen sharing
* End to end encryption
* Lobby and password protected rooms
* JWT authentication
* Visitor node redirects
* Recording
* Bandwidth estimation, so quality under congestion is poor

## License

GPL-3.0-or-later. The repository follows the REUSE specification, so every file carries its
copyright and license information.
