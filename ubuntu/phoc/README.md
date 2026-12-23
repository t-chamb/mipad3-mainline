# phoc for the tablet's Ubuntu 26.04

Phosh's compositor, phoc, from Ubuntu's own source package (0.54.0-1, which is Debian's)
with one patch, rebuilt for arm64 as `0.54.0-1+cappu1`. apt installs it over Ubuntu's
build. `apply-tuning.sh` and `build-rootfs.sh` install it; [docs/ubuntu.md](../../docs/ubuntu.md)
has the measurements ("Sessions").

| patch | what |
|---|---|
| `0001-render-draw-opaque-surfaces-without-blending.patch` | phoc drew every surface with an alpha channel blended, opaque or not; only wlroots' GLES renderer turns blending off by itself, and only for buffers without alpha. A surface whose opaque region covers what is drawn of it is now drawn without blending, as wlroots' scene graph does. Phosh's wallpaper is such a surface (a GTK window with an opaque background); blended, it made the GX6250 shade the output's clear under it at every frame. phoc's GPU time per frame with a maximised client went from 10.8 to 7.8 ms (mesa-cappu cappu21, 60 fps either way) |

The patch is not upstream (`Forwarded: no`). Its header gives the reasoning: the opaque
region is mapped into the output's coordinates with the same scaling, rounding and
transform as the surface's box, and a surface that is only partly opaque where it is
drawn stays blended as a whole.

## Build

`build-phoc.sh` (as root) builds in an arm64 chroot made from Ubuntu's
`ubuntu-base-26.04.1-base-arm64.tar.gz`, run on an x86-64 host through qemu-user, the
same way as [../gst-plugins-good/README.md](../gst-plugins-good/README.md) describes,
including the two steps that run on the host (the source unpacked by the host's
`dpkg-source`, the packages put together by the host's `dh_builddeb`):

```sh
build-phoc.sh setup     # the chroot and the build dependencies
build-phoc.sh build     # source, patch, changelog entry, build, test suite, packages
```

Without a stage it runs both; `check` runs the test suite again, `package` makes the
packages again from a built tree, and `shell` opens a shell in the chroot. The packages
(with the debug symbols as `.ddeb`), the `.buildinfo` and `.changes`, a `SHA256SUMS` of
the `.deb` files and the patch end up in `/ssd/tmp/cappu-perf/phoc/out` (`B=` to
change). `VERSION=` names the Ubuntu version to build on, `LOCAL=` the suffix.

phoc's test suite runs between the build and the packages (`NOCHECK=1` skips it), on
Xvfb with the pixman renderer, as phoc's `tests/meson.build` sets up. Ubuntu's build
does not run it: the test command in `debian/rules` is indented with spaces, so make
reads it as a variable assignment. For `0.54.0-1+cappu1` all 19 tests passed. The
screenshot tests draw clients without alpha, whose opaque region is the whole surface,
so they go through the unblended path of the patch.

Compared with Ubuntu's build of 0.54.0-1, the `phoc` package has the same files, modes
and dependencies.

## Install, and Ubuntu's updates

```sh
apt install ./phoc_0.54.0-1+cappu1_arm64.deb
```

then log out and in (or `systemctl stop gdm3 user@1000.service; systemctl start gdm3`).
`apt install --allow-downgrades phoc=0.54.0-1` goes back to Ubuntu's build.

No APT pin is needed, unlike the GStreamer package: an Ubuntu update of 0.54.0-1
(0.54.0-1ubuntu0.1 or 0.54.0-1build1) sorts below 0.54.0-1+cappu1, and apt never
installs a lower version on its own. The other side of that is that apt does not offer
such an update either, security fixes included. `apply-tuning.sh` and `build-rootfs.sh`
refuse to install the package once the archive has a newer version than the one it is
built on; rebuild with `VERSION=` set to that version. A new Debian version (0.54.0-2,
0.55) sorts above and would replace the patched build, without the patch.
