<!--
SPDX-FileCopyrightText: 2026 KRdp-M contributors
SPDX-License-Identifier: BSD-2-Clause
-->

# Virtual displays

Instead of streaming the monitors connected to the computer, a remote session
can get its own virtual monitor that matches the client:

- It is created at the size and scale the client asks for when it connects.
- It is resized whenever the client asks for a different size, e.g. when the
  client window is resized or goes fullscreen. Use `/dynamic-resolution` with
  FreeRDP, Remmina's "Dynamic resolution update" or the default behaviour of
  the Windows Remote Desktop client. Windows stay where they are when resizing.
- Sizes are adjusted to KWin's generated CVT display modes and even dimensions
  for video encoding, within the requested size and configured limits. For
  example, 1650x1064 becomes 1648x1064; 1366x768 stays unchanged.

How remote sessions use the displays is configured in System Settings ›
Remote Desktop › Displays, with `VirtualDisplayMode` in the `[VirtualDisplay]`
group of `krdpserverrc` or with `--virtual-display`:

| Mode | Behaviour |
|------|-----------|
| `Disabled` | Stream the monitors of the computer, like upstream KRdp. |
| `Extend` | Add a virtual monitor matching the client next to the monitors. |
| `Exclusive` (default) | Only use a virtual monitor matching the client. The monitors of the computer are turned off while a client is connected. |

## Multiple monitors

Clients with several monitors get a virtual monitor for each of them,
arranged like on the client, with windows moving between them as usual.
Pointer input goes to the monitor the pointer is on.

- **KRDC 26.12 or newer**: set *Resolution* to *Use All Screens Resolution* in
  the connection settings. KRDC-M has this setting once it is based on KRDC
  26.12; versions based on 26.08 use a single monitor.
- **FreeRDP**: `xfreerdp3 /multimon` or `sdl-freerdp3 /multimon`, with
  `/dynamic-resolution` for a single monitor that follows the window.
- **Windows Remote Desktop**: "Use all my monitors for the remote session".

With *Resolution* set to *Current Window Size*, KRDC and KRDC-M use a single
monitor that follows the size of their window.

The monitors are created when the client connects. Moving or resizing them
during a session is supported for clients that report it; to use a different
number of monitors, reconnect. Multiple monitors need the Plasma screencasting
protocol; through the portal only the primary monitor is used.

## Getting the monitors back

In exclusive mode the monitors of the computer are turned off while a client is
connected. They are only turned off once the virtual monitor exists, and their
layout is saved before changing anything. They are turned back on with the
saved layout when:

- the last client disconnects;
- someone at the computer presses **Meta+Ctrl+Alt+R** (configurable in System
  Settings › Shortcuts › Return Displays to This Computer). This runs
  `krdpserver --return-displays` as a separate process, so it also works if
  krdpserver does not respond;
- someone at the computer uses the keyboard or mouse while the remote user is
  idle for a moment (`DetectLocalInput`), or plugs in or turns on a monitor;
- "Return Displays to This Computer" is picked from the tray icon;
- krdpserver exits, or crashes: KWin itself restores the layout of the monitors
  as soon as the virtual monitor disappears, and krdpserver additionally
  restores its saved layout when it starts again and in `ExecStopPost` of its
  systemd unit (`krdpserver --restore-displays`).

When the monitors are given back to someone at the computer while a remote
user is still connected, the screen is locked first (`LockOnLocalTakeover`),
so they can not see the desktop of the remote user. Remote clients continue on
their virtual monitors next to the monitors, or are disconnected if
`DisconnectOnLocalTakeover` is set. The next remote session is exclusive again.

## Configuration

All keys are in the `[VirtualDisplay]` group of `~/.config/krdpserverrc`:

| Key | Default | Description |
|-----|---------|-------------|
| `VirtualDisplayMode` | `Exclusive` | `Disabled`, `Extend` or `Exclusive`, see above. |
| `MaximumWidth`, `MaximumHeight` | `4096` | Largest virtual monitor that gets created, clients asking for more get this size. |
| `DetectLocalInput` | `true` | Give the monitors back when local input is detected. |
| `LockOnLocalTakeover` | `true` | Lock the screen before giving the monitors back while a remote user is connected. |
| `DisconnectOnLocalTakeover` | `false` | Disconnect remote clients when giving the monitors back. |
| `ExternalVirtualOutputs` | empty | Outputs of other remote desktop servers that count as remote sessions, see below. |

```bash
kwriteconfig6 --file krdpserverrc --group VirtualDisplay --key VirtualDisplayMode Extend
systemctl --user restart app-org.kde.krdpserver.service
```

## Other remote desktop servers

Other programs can stream a virtual monitor of their own, e.g. Sunshine for
Moonlight clients. In exclusive mode krdpserver only ever turns off the
monitors of the computer, virtual outputs of other programs are left alone.
To have the monitors turned off while such a program streams too, list the
name of its output in `ExternalVirtualOutputs`. While that output exists it
counts as a remote session: the monitors are turned off and their layout is
saved, and they come back once the last remote session, RDP or not, is gone.
That way only krdpserver turns the monitors off and on while RDP and the
other program are used at the same time.

```bash
kwriteconfig6 --file krdpserverrc --group VirtualDisplay --key ExternalVirtualOutputs Virtual-sunshine
systemctl --user restart app-org.kde.krdpserver.service
```

Things to know:

- The monitors are off for as long as the output exists, not only while a
  client is streaming. Create the output only while the program runs.
- Its input is usually injected like local input (Sunshine uses uinput), so
  local input is not detected while an external output exists. Use
  **Meta+Ctrl+Alt+R** to get the monitors back, the screen gets locked first.
  The next RDP session is exclusive again.
- KWin remembers the layout of the outputs for every set of outputs. When the
  output appears after it existed during an earlier remote session, KWin turns
  the monitors off by itself, also when krdpserver is not running. The
  shortcut turns them back on then, and they come back by themselves when the
  output disappears.
- When krdpserver stops or restarts while the output exists, it gives the
  monitors back without locking the screen, and turns them off again once it
  runs.

## Requirements

- KWin 6.6 or newer, which supports custom modes on virtual outputs.
- The Plasma screencasting protocol is used for virtual monitors when
  available (it is for krdpserver started through its systemd unit or desktop
  file), the remote desktop portal otherwise.
