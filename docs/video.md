<!--
SPDX-FileCopyrightText: 2026 KRdp-M contributors
SPDX-License-Identifier: BSD-2-Clause
-->

# Video encoding

| Client | Codec |
|--------|-------|
| Uses FreeRDP-M, e.g. KRDC-M, and the GPU of the server encodes AV1 | AV1 |
| Any other client with H.264 | H.264: NVENC on NVIDIA GPUs, VAAPI or software through KPipeWire otherwise |
| Client without H.264 | The progressive codec of RDP |

Set these variables in the environment of krdpserver to change that, e.g. with
`systemctl --user edit app-org.kde.krdpserver.service`:

| Variable | Effect |
|----------|--------|
| `KRDP_DISABLE_AV1=1` | Never use AV1. |
| `KRDP_DISABLE_NVENC=1` | Encode H.264 with KPipeWire, also on NVIDIA GPUs. |
| `KRDP_DISABLE_H264=1` | Never use H.264. |
| `KRDP_AV1_BITRATE=20000` | Bitrate ceiling of AV1 in kbit/s, see [Frame pacing](#frame-pacing). |

```ini
[Service]
Environment=KRDP_DISABLE_NVENC=1
```

## Hardware encoding on NVIDIA GPUs

KRdp encodes H.264 with KPipeWire, which only does hardware encoding through
VAAPI. The NVIDIA driver has no VAAPI encoding, so upstream KRdp encodes in
software on NVIDIA GPUs. KRdp-M encodes with NVENC instead, through FFmpeg:

- It is used automatically when the NVIDIA driver is loaded and FFmpeg was
  built with NVENC (it is on Arch Linux and CachyOS), for clients using H.264.
- If NVENC does not work, e.g. because the GPU has no NVENC, KPipeWire takes
  over for the rest of the session.
- The frames are converted to YUV on the CPU, with up to 4 threads, because
  NVENC would convert them to limited range colors that RDP clients show
  washed out. The encoding itself is done by the GPU.

The log of krdpserver says `Encoding monitor 0 with NVENC` when NVENC is used,
see [Logs](troubleshooting.md#logs).

## AV1 encoding

KRdp-M is built against [FreeRDP-M](https://github.com/maceeek/freerdp-m), a
fork of FreeRDP that encodes and decodes AV1 with the GPU: NVENC/NVDEC on
NVIDIA GPUs, VAAPI on AMD (e.g. Ryzen AI 300 with Radeon 860M) and Intel GPUs.
AV1 needs less bandwidth than H.264 for the same quality.

AV1 is an extension of FreeRDP to the RDP graphics pipeline
(`RDPGFX_CAPVERSION_FRDP_1`), so it is only used when both sides support it:

- The client uses FreeRDP-M, e.g. [KRDC-M](https://github.com/maceeek/krdc-m)
  or `xfreerdp3`/`sdl-freerdp3` of FreeRDP-M, with AV1 enabled (the default).
- A GPU of the server encodes AV1. Without one, AV1 is not offered: encoding
  it in software is too slow for a desktop.

Every other client, e.g. the Windows Remote Desktop client, Remmina or FreeRDP
itself, gets H.264 exactly as before. If AV1 stops working during a session,
the session continues with H.264 (or the progressive codec, for clients
without H.264).

Frames are encoded as a whole in 4:2:0, with the quality set in System
Settings. The log of krdpserver says `Encoding monitor 0 with AV1` when AV1 is
used.

## Frame pacing

A graphics surface waits for a key frame after it is created or reset. Resizing
only resets the stream once a frame at the new size arrives; repeated layout
requests do not recreate a decoder unnecessarily. Encoded reference frames are
kept when the connection is congested, while newer raw frames replace older
ones before encoding.

The target is 60 FPS. The acknowledgement turnaround controls a bounded window
of two to six frames, rather than dividing FPS by RTT and the number of pending
frames. Slow clients still reduce the requested rate and apply backpressure.

AV1 quality mode has a bitrate ceiling of 8 Mbit/s per megapixel, from 4 to
60 Mbit/s. Set `KRDP_AV1_BITRATE` in the server environment to override it, in
kbit/s (for example `20000`); `0` explicitly disables the ceiling. NVENC applies
the ceiling to constant quality, VAAPI uses VBR when a ceiling is requested.
This bounds encoder bursts; it does not measure or guarantee Wi-Fi capacity.

The [video statistics](troubleshooting.md#video-statistics) in the log show how a
session performs.
