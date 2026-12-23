<!--
SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>
SPDX-FileCopyrightText: 2026 KRdp-M contributors
SPDX-License-Identifier: BSD-2-Clause
-->

# Configuration

Most settings are in System Settings › Remote Desktop. They are stored in
`~/.config/krdpserverrc`. Restart the server to apply changes:

```bash
systemctl --user restart app-org.kde.krdpserver.service
```

## Settings

Keys in the `[General]` group of `krdpserverrc`:

| Key | Default | Description |
|-----|---------|-------------|
| `ListenPort` | `3389` | The port the server listens on. |
| `Quality` | `75` | Video quality, from 0 (lowest) to 100 (highest). |
| `Users` | empty | Users that can log in, besides the system user. Their passwords are kept in the keychain, so add them in System Settings. |
| `SystemUserEnabled` | `false` | Whether your system user can log in with the system password. |
| `Autostart` | `false` | Whether the server starts on login. Change it in System Settings, which also enables the systemd unit. |
| `AutogenerateCertificates` | `true` | Whether System Settings generates a certificate when none is set. |
| `Certificate`, `CertificateKey` | empty | Paths of the TLS certificate and its key. |
| `DriveRedirection` | `true` | Whether clients can share folders, see [Shared folders](shared-folders.md). |

The `[VirtualDisplay]` group is described in
[Virtual displays](displays.md#configuration).

## Command line options

Options override the settings. `krdpserver --help` lists all of them.

| Option | Description |
|--------|-------------|
| `-u`, `--username <username>` | The username for logging in, instead of the users in the settings. |
| `-p`, `--password <password>` | The password for that username. |
| `--address <address>` | The address to listen on. Defaults to all interfaces. |
| `--port <port>` | The port to listen on. |
| `--certificate <file>` | The TLS certificate. |
| `--certificate-key <file>` | The key of the TLS certificate. |
| `--monitor <index>` | Stream this monitor of the computer instead of using a virtual display. |
| `--virtual-monitor <data>` | Use a virtual monitor of a fixed size, e.g. `1920x1080@1`. Can not be combined with `--monitor`. |
| `--virtual-display <mode>` | How remote sessions use the displays: `disabled`, `extend` or `exclusive`. |
| `--quality <quality>` | Video quality, from 0 (lowest) to 100 (highest). |
| `--no-drive-redirection` | Do not let clients share folders. |
| `--plasma` | Use the Plasma protocols instead of the remote desktop portal. |
| `--return-displays` | Turn the monitors back on while a remote session uses them exclusively, then exit. |
| `--restore-displays` | Restore the monitors if a previous instance did not exit cleanly, then exit. |

## Security

- The server listens on all interfaces of the computer by default. Use
  `--address` to limit it to one.
- The connection is encrypted with TLS, which needs a certificate and its key.
  krdpserver does not start without them. System Settings generates a
  self-signed certificate, or you can choose your own.
- Clients log in with NLA. When the system user can log in
  (`SystemUserEnabled`), all users log in with TLS security instead, because
  the system password is checked with PAM.

## Setup without System Settings

This is useful when you have access over SSH but have not configured KRdp-M
yet.

```bash
# Authorize the krdpserver for remote desktop access
flatpak permission-set kde-authorized remote-desktop org.kde.krdpserver yes

# Generate a server certificate
mkdir --parents "$HOME/.local/share/krdpserver"
certificatePath="$HOME/.local/share/krdpserver/krdp.crt"
certificateKeyPath="$HOME/.local/share/krdpserver/krdp.key"
openssl req -nodes -new -x509 -keyout "$certificateKeyPath" -out "$certificatePath" -days 3650 -batch

# Configure the certificate and enable system user authentication
kwriteconfig6 --file krdpserverrc --group General --key Certificate "$certificatePath"
kwriteconfig6 --file krdpserverrc --group General --key CertificateKey "$certificateKeyPath"
kwriteconfig6 --file krdpserverrc --group General --key SystemUserEnabled true

# Enable/restart the systemd service
systemctl --user enable --now app-org.kde.krdpserver.service
systemctl --user restart app-org.kde.krdpserver.service
```

## SDDM autologin

Since SDDM currently has no RDP support, you either need to already be logged in,
or let SDDM log in automatically.

**Mind that your session starts physically unlocked on your PC.**
**Also when you are remote logging into your session it will be physically unlocked.**

```bash
# Configure autologin for your current user
user=$(whoami)
sudo kwriteconfig6 --file /etc/sddm.conf.d/kde_settings.conf --group Autologin --key User $user

# Enable automatic relogin on logout to avoid scenarios where the system is stuck on sddm
sudo kwriteconfig6 --file /etc/sddm.conf.d/kde_settings.conf --group Autologin --key Relogin true

# Restart sddm to force an autologin (don't run this if you are already logged in :D)
## systemctl restart sddm.service
```
