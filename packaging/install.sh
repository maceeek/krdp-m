#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 KRdp-M contributors
# SPDX-License-Identifier: CC0-1.0

# Installs KRdp-M, the RDP server, together with the FreeRDP-M library it needs,
# on Arch Linux and distributions based on it. Safe to run again to update.
set -euo pipefail

# When piped from curl, do nothing until Bash has received the complete body.
main() {
name='KRdp-M (server)'
repositories=(freerdp-m krdp-m)
base_url=https://github.com/maceeek

die() { printf '%s installer: %s\n' "$name" "$*" >&2; exit 1; }

case "${1:-}" in
    '') ;;
    -h|--help)
        printf 'Usage: bash install.sh\n\nInstalls or updates %s and FreeRDP-M on Arch Linux based systems.\n' "$name"
        printf 'pacman shows what it installs and replaces, and asks before doing so.\n'
        exit 0 ;;
    *) die "Unknown option: $1 (see --help)" ;;
esac

is_arch() {
    local ID='' ID_LIKE=''
    # shellcheck disable=SC1091
    . /etc/os-release 2>/dev/null || true
    [[ " $ID $ID_LIKE " == *' arch '* ]] && command -v pacman >/dev/null
}
is_arch || die "Only Arch Linux and distributions based on it have packages. Elsewhere build it from source: $base_url/${repositories[-1]}"
[[ $(uname -m) == x86_64 ]] || die 'x86-64 is required.'
((EUID != 0)) || die 'Run this installer as your normal user, without sudo.'

# Standard input is this script when it is piped from curl, pacman asks on the terminal.
{ exec 3</dev/tty; } 2>/dev/null || die 'There is no terminal to ask on.'

if ! pacman -Qq base-devel git >/dev/null 2>&1; then
    sudo pacman -S --needed base-devel git <&3
fi

cache_dir=${XDG_CACHE_HOME:-$HOME/.cache}
mkdir -p "$cache_dir"
build_dir=$(mktemp -d "$cache_dir/${repositories[-1]}-install.XXXXXXXX")
trap 'rm -rf -- "$build_dir"' EXIT

# When an installed package was built, in seconds since the epoch.
build_date() { sed -n '/^%BUILDDATE%$/{n;p}' "/var/lib/pacman/local/$(pacman -Q "$1-git" | tr ' ' -)/desc"; }

# The version of a package ends with the commit it was built from, e.g. 6.8.4.r925.g8e37d43-1.
is_current() {
    local head version commit
    head=$(git ls-remote "$base_url/$1.git" HEAD) || die "Could not reach $base_url/$1"
    version=$(pacman -Q "$1-git" 2>/dev/null) || return 1
    commit=${version##*.g}
    [[ "$head" == "${commit%%-*}"* ]] || return 1
    # Updates of FreeRDP-M can change its ABI, so rebuild what was built before the installed one.
    (($(build_date "$1") >= $(build_date "${repositories[0]}")))
}

updating=
if pacman -Q krdp >/dev/null 2>&1; then updating=1; fi
changed=

for repository in "${repositories[@]}"; do
    if is_current "$repository"; then
        printf '==> %s is up to date\n' "$repository"
        continue
    fi
    printf '==> Building and installing %s\n' "$repository"
    printf '    If pacman asks whether to remove %s, answer y, the default is no.\n' "${repository%-m}"
    git clone --quiet --depth 1 "$base_url/$repository.git" "$build_dir/$repository"
    (cd "$build_dir/$repository/packaging/archlinux" && makepkg -sif <&3) ||
        die "$repository was not installed, see the messages above."
    changed=1
done

cat <<EOF

==> $name is ready
This is the server: it lets other devices connect to this computer.
Turn it on in System Settings > Remote Desktop.
Recommended client, with AV1: $base_url/krdc-m
EOF
if [[ $updating && $changed ]]; then
    cat <<EOF

If krdpserver is running, it is still the previous version. Restart it, which
disconnects current sessions:
    systemctl --user restart app-org.kde.krdpserver.service
EOF
fi
}
main "$@"
