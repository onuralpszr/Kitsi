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

Early development, and rough, but a call now carries audio and video.

Working today:

* Joining a conference over XMPP, anonymously, including the focus handshake and the chat room
* Sending Opus audio and VP8 video, and hearing everyone else
* Showing every remote camera at once, each labelled with whose it is, and your own in the corner
* Receiving VP8, VP9 and H264, so a room where somebody uses a different codec still works
* Muting and unmuting, both microphone and camera, without renegotiating the session
* Room chat, both reading and sending, with the history the room replays on join
* Private messages to one participant, and replying to one by tapping it
* An emoji picker beside the chat field
* The participant list, who is speaking, and who is a moderator
* Moderator actions: muting somebody else, or removing them from the room
* Obeying a moderator who mutes you
* Reaching the camera through PipeWire, so it can be shared with whatever else is using it,
  and through xdg-desktop-portal when there is no other way to it
* A prejoin screen for your name, the conference address, and camera and microphone toggles
* A settings dialog during a call for your name, your Gravatar address, your devices and the frame rate you send
* Switching camera or microphone during a call without leaving it

Not working yet:

* Sending anything but VP8. Other codecs are received but not produced.
* Retransmission of lost packets, which is the usual reason a picture breaks up.
* Screen sharing.

## Seeing what went wrong

Where Qt is built with journal support, which is the case on most distributions, it sends warnings
to the systemd journal rather than the terminal whenever output is not a console. Kitsi's own
diagnostics go the same way, so a failure can look like silence. Either follow the journal:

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

### Running from the build tree

The desktop portal identifies an application by its desktop file, and looks for it in the
usual data directories rather than next to the binary. Run `build/bin/kitsi` without
installing and the portal cannot place it, which it reports as:

```
Could not register app ID: App info not found for 'io.github.onuralpszr.Kitsi'
```

It is harmless while the camera can be opened directly, and it matters in a sandbox where the
portal is the only route to one. Either install properly, or point a copy of the desktop file at
the build:

```
sed "s|^Exec=kitsi|Exec=$PWD/build/bin/kitsi|" io.github.onuralpszr.Kitsi.desktop \
    > ~/.local/share/applications/io.github.onuralpszr.Kitsi.desktop
```

### Dependencies

* Qt 6.8 or newer: Core, Gui, Widgets, Qml, Quick, QuickControls2, Network, WebSockets, Xml, DBus
* KDE Frameworks 6.10 or newer: CoreAddons, I18n, Config, Kirigami, Kirigami Addons, Notifications
* GStreamer 1.26 or newer, with these plugins available at runtime:
  `webrtcbin`, `dtls`, `srtp`, `rtpmanager`, `opus`, `vpx`, `webrtcdsp`, `pipewire`, `jpeg`
  and `qml6glsink`

Kitsi decodes whatever the other participants send, so VP8, VP9 and H264 decoders are all worth
having. Sending is VP8 only for now.

#### Fedora

```
sudo dnf install cmake ninja-build extra-cmake-modules gcc-c++ \
    qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtwebsockets-devel \
    kf6-kcoreaddons-devel kf6-ki18n-devel kf6-kconfig-devel \
    kf6-kirigami-devel kf6-kirigami-addons-devel kf6-knotifications-devel \
    gstreamer1-devel gstreamer1-plugins-base-devel gstreamer1-plugins-bad-free-devel \
    gstreamer1-plugins-good gstreamer1-plugins-good-qt6 gstreamer1-plugins-bad-free
```

#### openSUSE Tumbleweed

```
sudo zypper install cmake ninja extra-cmake-modules gcc-c++ \
    qt6-base-devel qt6-declarative-devel qt6-websockets-devel \
    kcoreaddons-devel ki18n-devel kconfig-devel \
    kirigami6-devel kirigami-addons-devel knotifications-devel \
    gstreamer-devel gstreamer-plugins-base-devel gstreamer-plugins-bad-devel \
    gstreamer-plugins-good gstreamer-plugins-good-qt6 gstreamer-plugins-bad
```

#### Ubuntu

Needs 25.04 or newer for Qt 6.8 and KDE Frameworks 6.10.

```
sudo apt install cmake ninja-build extra-cmake-modules g++ \
    qt6-base-dev qt6-declarative-dev qt6-websockets-dev \
    libkf6coreaddons-dev libkf6i18n-dev libkf6config-dev \
    libkf6kirigami-dev kirigami-addons-dev libkf6notifications-dev \
    libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libgstreamer-plugins-bad1.0-dev \
    gstreamer1.0-plugins-good gstreamer1.0-qt6 gstreamer1.0-plugins-bad gstreamer1.0-pipewire
```

Package names move around between releases. If cmake stops with a missing dependency, the name it
prints is the one to search for.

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
* Retransmission of our own video, since we do not declare an RTX stream
* Private Messaging, since the XMPP MAM extension is not implemented

## License

GPL-3.0-or-later. The repository follows the REUSE specification, so every file carries its
copyright and license information.
