# Watch Party (experimental Qt desktop feature)

This branch adds **Tools > Watch Party** to VLC's desktop interface. Playback remains in VLC. No companion application, browser, or HTTP remote-control interface is involved.

Open the same local seekable video on every computer. Open Tools > Watch Party and click **Verify current video**. Verification reads the entire file with SHA-256 in bounded chunks while keeping the UI responsive. Enter the same relay URL on each computer. One viewer creates a room and shares its eight-character code; other viewers join using that code. The host controls playback through VLC's normal controls. Guests follow the host, and everyone can use the dialog's plain-text chat. Closing the dialog hides it while synchronization continues; click Leave to disconnect.

The client checks full-file hash, size, and duration before admitting a viewer. It estimates the relay clock offset from round-trip samples, polls every 300 ms, seeks on large drift, and adjusts playback rate by up to 4% on smaller drift. File changes, player changes, unready members, and network failures pause playback. Guests' local playback changes are corrected on the next poll. This is best-effort synchronization, not a frame-perfect guarantee. Audio and subtitle selections remain local.

## Relay

Node.js 22+ is required on the relay server, not on VLC clients. Run:

```
cd extras/watchparty/relay
node src/relay.js
```

The default relay listens on 127.0.0.1:8787 for local testing. For internet use, put the relay behind an HTTPS reverse proxy and provide that public URL to all viewers. There is no hosted public service included. Never expose VLC's HTTP control interface for this feature.

Only hashes, sizes, durations, readiness, timing, and chat reach the relay; videos and local paths stay local. Room codes authorize joining; bearer tokens authorize member updates. Messages are limited to 1,000 characters, rate-limited, and retained in memory for the latest 100 messages. A new member can read that history. The relay operator can read messages; chat is not end-to-end encrypted. Closing the room or restarting the relay removes its history. The host leaving closes the room. Rooms expire after six hours of inactivity.

## Build and validation status

Base: upstream master commit `7eda1c152d70b1959f5ecdb1f99a9f0995493d2d`. This targets the VLC 4 development Qt interface, not the installed VLC 3 binary. Both Automake and Meson source lists include the dialog and its moc header; Qt Network is an explicit dependency. Follow the repository's normal desktop/Windows build instructions with Qt >= 6.8 and VLC's required dependencies.

Relay regression tests: `cd extras/watchparty/relay && node --test`.

The Qt client has not yet been compiled or exercised in a full VLC build on the development machine because Qt and the VLC build dependencies are unavailable. A successful relay test does not validate the C++ client. Before release, build VLC, test two independent desktop clients with real video over the internet, test TLS errors, seeking, disconnections, media changes, and shutdown, and add Qt client tests. This branch is an experimental source integration, not an official VideoLAN release or a verified Windows binary.

VLC's GitHub repository mirrors VideoLAN's repository. Upstream contribution requires a merge request at https://code.videolan.org/videolan/vlc; a personal GitHub fork does not change the official VLC release.
