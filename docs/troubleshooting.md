<!--
SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>
SPDX-FileCopyrightText: 2026 KRdp-M contributors
SPDX-License-Identifier: BSD-2-Clause
-->

# Troubleshooting

## Logs

```bash
journalctl --user -u app-org.kde.krdpserver.service -f
```

To see more, run krdpserver in a terminal with debug messages:

```bash
systemctl --user stop app-org.kde.krdpserver.service
QT_LOGGING_RULES="org.kde.krdp*=true" krdpserver
```

`Encoding monitor 0 with AV1` or `Encoding monitor 0 with NVENC` says which
[encoder](video.md) is used.

## Video statistics

Every five seconds of activity, `Video stats` reports requested, sent and
acknowledged FPS, Mbit/s, key frames, RTT, acknowledgement turnaround, pending
frames and queued packets. `Encoder stats` reports mean encoding time and raw
frames replaced before encoding. These distinguish source/encoding starvation
from a slow network or client. Idle or unchanged desktops naturally send fewer
frames than the requested maximum.

## Clients

Known to work:

- [KRDC-M](https://github.com/maceeek/krdc-m), the matching client
- `xfreerdp3`, `sdl-freerdp3` and wlFreeRDP from FreeRDP
- Remmina
- Thincast Remote Desktop Client
- Windows Remote Desktop, at least the one of a recent Windows 10

Upstream KRdp lists Microsoft's Remote Desktop client for Android as not
working, because it does not seem to enable H.264.

Usernames are case-sensitive, unlike on Windows.

## Known limitations

- Only video, remote input, the text clipboard and shared folders are
  supported. There is no sound.
- The client has to support the graphics pipeline extension of RDP.
- With software encoding the quality setting might have no effect.
- Some GPUs limit the size of the frames they can encode. Larger ones are
  encoded in software.
