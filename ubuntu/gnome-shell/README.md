# gnome-shell for the tablet's Ubuntu 26.04

Ubuntu's own source package of gnome-shell (50.1-0ubuntu1.5) with two patches to the
on-screen keyboard, rebuilt for arm64 as `50.1-0ubuntu1.5+cappu1`. apt installs it over
Ubuntu's build, and the next Ubuntu update of the package replaces it.

At the panel's scale (1536x2048 at 2.67, 576x768 logical pixels) GNOME gave the on-screen
keyboard a quarter of the screen height, 192 pixels, while its suggestion row and four rows
of keys need about 226: the bottom row (space, emoji, language, hide) was below the screen.

| patch | what |
|---|---|
| `0001-keyboard-measure-the-minimum-height-without-the-fixed-size.patch` | `Keyboard._relayout()` raises the height to the keyboard's minimum, but read that minimum with `get_preferred_height()` while the height it had set before was still fixed, so it read back its own earlier height. The size is now unset before measuring. GNOME Shell's main branch has the same code |
| `0002-keyboard-pass-on-events-without-a-target-in-maybehandleevent.patch` | on the lock screen, touch events without a target actor made `maybeHandleEvent()` throw ("Argument descendant may not be null"). main no longer has the function, so this one is for 50 only |

0001 is not upstream yet (`Forwarded: no`). Installed on the tablet on 2026-12-23; after
the session restart all four rows of keys fit on the screen.

## Build

`build-gnome-shell.sh` (as root) works like `../gst-plugins-good/build-gst-good.sh`: an
arm64 chroot made from Ubuntu's `ubuntu-base-26.04.1-base-arm64.tar.gz` (checked against
the `SHA256SUMS` beside it), run on an x86-64 host through qemu-user, Ubuntu's source
package from `apt-get source`, the patches appended to its quilt series and a changelog
entry with the local version:

```sh
build-gnome-shell.sh setup     # the chroot and the build dependencies
build-gnome-shell.sh build     # source, patches, changelog entry, build, packages
```

`source` only unpacks the source (to write patches against), `package` makes the binary
packages again from a built tree and `shell` opens a shell in the chroot. Both the
architecture-dependent and the `all` packages are built, because `gnome-shell` depends on
the same version of `gnome-shell-common`. The packages, the `.buildinfo` and `.changes`, a
`SHA256SUMS` of the `.deb` files and the patches end up in `/ssd/tmp/gnome-shell-build/out`
(`B=` to change). The test suite is not run (`nocheck`). The same two steps as for
gst-plugins-good run on the host, for the same reason (qemu-user 8.2 has no `openat2()`):
unpacking the source and `dh_builddeb`.

## Install

```sh
apt install ./gnome-shell_50.1-0ubuntu1.5+cappu1_arm64.deb \
            ./gnome-shell-common_50.1-0ubuntu1.5+cappu1_all.deb
systemctl restart gdm3    # ends the session; GDM logs in again on its own
```
