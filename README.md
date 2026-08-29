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

Early development, and usable for text only so far.

Working today:

* Joining a conference over XMPP, anonymously, including the focus handshake and the chat room
* Room chat, both reading and sending, with the history the room replays on join
* The participant list
* Local camera preview and picking which camera and microphone to use
* A prejoin screen for your name, the conference address, and camera and microphone toggles

Not working yet, so you can be read but not seen or heard:

* Sending or receiving audio
* Sending or receiving video

## Seeing what went wrong

On Fedora, and anywhere else Qt is built with journal support, Qt sends warnings to the systemd
journal rather than the terminal whenever output is not a console. Kitsi's own diagnostics go the
same way, so a failure can look like silence. Either follow the journal:

```
journalctl --user -f
```

or force the messages back to the terminal:

```
QT_FORCE_STDERR_LOGGING=1 QT_LOGGING_RULES="org.kde.kitsi.*=true" kitsi
```

## Tools

`kitsi-probe` is a headless client used to develop against the protocol:

```
kitsi-probe https://meet.example.org/room --nick yourname --save-offer offer.xml
kitsi-probe --translate offer.xml
```

The first joins a conference and prints every stanza exchanged. The second converts a captured
Jingle offer into SDP without touching the network, which is how the translation layer is
debugged.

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
