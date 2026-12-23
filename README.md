# KRdp-M

KRdp-M is an RDP server for KDE Plasma: it lets you use your desktop from
another device. It is a fork of [KRdp](https://invent.kde.org/plasma/krdp), the
server that comes with Plasma.

Compared with KRdp, it adds:

- Virtual displays that follow the size of the client window, while the
  monitors of the computer are turned off
- Several monitors, with FreeRDP (`/multimon`) and Microsoft's client
- Hardware encoding on NVIDIA GPUs (NVENC)
- AV1, which needs less bandwidth than H.264 for the same quality
- Shared folders of the client in `~/thinclient_drives`

This is the server, the matching client is
[KRDC-M](https://github.com/maceeek/krdc-m). Other RDP clients (Microsoft's,
Remmina, stock FreeRDP) work too and use H.264. KRDC-M does not support several
monitors. KRdp-M is based on KRdp 6.8.4 and needs Plasma 6.8.

## Installation

On Arch Linux, CachyOS and other distributions based on Arch:

```bash
curl -fsSL https://raw.githubusercontent.com/maceeek/krdp-m/main/packaging/install.sh | bash
```

Run it again to update. It also installs
[FreeRDP-M](https://github.com/maceeek/freerdp-m); answer `y` when pacman asks
whether to replace the stock `freerdp` and `krdp` packages.

Other ways to install: [docs/installation.md](docs/installation.md).

## Usage

1. Open System Settings › Remote Desktop, allow your system user or add
   another one, and turn on *Enable RDP server*. Check *Automatically on login*
   to have it start by itself.
2. Connect with a client to one of the addresses shown there, e.g. in KRDC-M or
   with `xfreerdp3 /v:<address> /u:<user> /dynamic-resolution`.
3. The monitors come back when you disconnect. To get them back earlier, press
   **Meta+Ctrl+Alt+R** at the computer.

After an update, restart the server. This disconnects current sessions:

```bash
systemctl --user restart app-org.kde.krdpserver.service
```

## Documentation

- [Installation](docs/installation.md): manually, with paru, other distributions
- [Configuration](docs/configuration.md): settings, command line, security, setup over SSH
- [Virtual displays](docs/displays.md): modes, several monitors, use next to Sunshine
- [Video encoding](docs/video.md): NVENC, AV1, bitrate
- [Shared folders](docs/shared-folders.md): how they work and how to turn them off
- [Troubleshooting](docs/troubleshooting.md): logs, clients, known limitations
- [KRDC-M](https://github.com/maceeek/krdc-m): the matching client
- [FreeRDP-M](https://github.com/maceeek/freerdp-m): the RDP library with AV1

## License

KRdp-M is under the same licenses as [KRdp](https://invent.kde.org/plasma/krdp)
by Arjen Hiemstra and the KDE community, mostly LGPL 2.1 or 3. Source files name
their license, the texts are in [LICENSES](LICENSES).
