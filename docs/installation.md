<!--
SPDX-FileCopyrightText: 2026 KRdp-M contributors
SPDX-License-Identifier: BSD-2-Clause
-->

# Installation

## Install script

```bash
curl -fsSL https://raw.githubusercontent.com/maceeek/krdp-m/main/packaging/install.sh | bash
```

This works on Arch Linux, CachyOS and other distributions based on Arch, on
x86-64. Run it as your normal user, without `sudo`. It installs KRdp-M and
[FreeRDP-M](https://github.com/maceeek/freerdp-m), which KRdp-M needs. Both are
built from their `main` branch with their PKGBUILDs.

pacman asks before it replaces the `freerdp` and `krdp` packages. Answer `y`,
the default is no.

Run the same command again to update. It skips what is up to date.

## Manually

Install [FreeRDP-M](https://github.com/maceeek/freerdp-m#installing-on-arch-linux-and-cachyos)
first, it replaces the `freerdp` package. Then:

```bash
git clone https://github.com/maceeek/krdp-m.git
cd krdp-m/packaging/archlinux
makepkg -si
```

This builds the `krdp-m-git` package from the `main` branch, which replaces
`krdp`. To update it, run `makepkg -si` again in the same directory:

```bash
cd krdp-m/packaging/archlinux
git pull
makepkg -si
```

## With paru

paru can install and update the package straight from this repository, like
a package from the AUR. Add it as a PKGBUILD repository to `/etc/paru.conf`:

```ini
[krdp-m]
Url = https://github.com/maceeek/krdp-m.git
Path = packaging/archlinux
```

Then install it once with paru, so paru knows where it comes from:

```bash
paru -Sya
paru -S krdp-m-git
```

Every commit on `main` is a new version. As it is a `-git` package, paru looks
for them with `paru -Syu --devel`, or always with plain `paru -Syu` after
adding `Devel` to the `[options]` of `/etc/paru.conf`. The package is built
locally against the installed libraries, like any package from the AUR.

## Restarting after an update

krdpserver keeps running the previous version until it is restarted, which
disconnects current sessions:

```bash
systemctl --user restart app-org.kde.krdpserver.service
```

## Other distributions

There are no packages for other distributions, build KRdp-M from source with
CMake. It needs the libraries of Plasma 6.8, FFmpeg, FUSE 3 and
[FreeRDP-M](https://github.com/maceeek/freerdp-m) built with
`-DWITH_GFX_AV1=ON`. The stock FreeRDP does not work. `CMakeLists.txt` and the
[PKGBUILD](../packaging/archlinux/PKGBUILD) list all dependencies.
