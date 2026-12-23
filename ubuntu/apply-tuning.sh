#!/bin/bash
# Bring a running Ubuntu on the Mi Pad 3 to the tuning that build-rootfs.sh gives a new
# image, so that the tablet and a rebuilt image agree:
#   1. crash policy (no panic on a hung task, soft lockup or oops), zram swap settings,
#      systemd's boot status lines
#   2. no ModemManager, cellbroadcastd, fwupd, switcheroo-control or crash reporting; the
#      Phosh session without IBus, GNOME's smartcard, WWAN, print and USB-protection
#      helpers, the calendar reminders and Lomiri's network indicator; apt's daily jobs
#      at the lowest priority
#   3. LVM autoactivates only linux_root, so LineageOS 24's volumes stay inactive
#   4. the VPU firmware, v4l-utils and the patched gstreamer1.0-plugins-good, kept over
#      Ubuntu's updates by an APT pin
#   5. the patched phoc (opaque surfaces drawn without blending)
#   6. a CPU floor (cpu.uclamp.min 65) for the session's shells and the applications
# The files and the units to mask are those of files/tuning.list, the list build-rootfs.sh
# installs from; the packages are the same as there. Sound is not touched, nothing is
# restarted except what removing a package stops, and the tablet is not rebooted: the
# script says which changes wait for the next login or boot. Running it again changes
# nothing that is already in place.
#
# On the host, in this directory (bundle: this script, files/ and the newest +cappu
# package of each patched package, gstreamer1.0-plugins-good from GST_OUT, default
# /ssd/tmp/gst-build/out, and phoc from PHOC_OUT, default /ssd/tmp/cappu-perf/phoc/out,
# each checked against the SHA256SUMS there), over the USB link:
#   ./apply-tuning.sh bundle | ssh -o UserKnownHostsFile=bench/known_hosts.mipad3 \
#     -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2 \
#     'd=$(mktemp -d /var/tmp/cappu-tuning.XXXXXX) && chmod 755 "$d" && tar -xf - -C "$d" && "$d"/apply-tuning.sh'
# A new directory for every bundle: unpacked over an older one, the older package would
# still be in debs/ beside the new one.
# On the tablet, as root, from an unpacked bundle:
#   apply-tuning.sh [apply]
# Files it replaces are kept first under /var/backups/cappu-tuning/DATE/.
# ROOT=DIR apply-tuning.sh: the file and mask steps against the directory tree DIR (a test
# on the host, as any user); the package, sysctl and systemd steps are only printed.
set -euo pipefail
H=$(dirname "$(readlink -f "$0")")
ROOT=${ROOT:-}
# The patched packages: Ubuntu's source package with patches and a +cappuN version
# suffix, each "name, where its build leaves it on the host, the script that builds it".
PATCHED=(
  "gstreamer1.0-plugins-good ${GST_OUT:-/ssd/tmp/gst-build/out} gst-good/build-gst-good.sh"
  "phoc ${PHOC_OUT:-/ssd/tmp/cappu-perf/phoc/out} phoc/build-phoc.sh"
)
APT=(env DEBIAN_FRONTEND=noninteractive apt-get -y -o DPkg::Lock::Timeout=300)

say() { echo "apply-tuning: $*"; }
die() { echo "apply-tuning: $*" >&2; exit 1; }
# the newest of the Debian versions on stdin
newest() { local v n=""; while read -r v; do [ -n "$v" ] || continue; { [ -z "$n" ] || dpkg --compare-versions "$v" gt "$n"; } && n=$v; done; echo "$n"; }
installed_version() { { dpkg-query -W -f '${db:Status-Abbrev} ${Version}\n' "$1" 2>/dev/null || true; } | sed -n 's/^ii  *//p'; }
in_list() { local x=$1; shift; local y; for y in "$@"; do [ "$x" = "$y" ] && return 0; done; return 1; }
# the package names of the Purg and Remv lines of an apt-get -s run
removed_by() { local out; out=$("$@" -o DPkg::Lock::Timeout=300) || return 1; awk '/^(Purg|Remv) /{sub(/:.*/,"",$2); print $2}' <<<"$out" | sort -u; }

bundle() {
  local entry name out script deb sum
  [ -f "$H/files/tuning.list" ] || die "no files/tuning.list beside this script"
  STAGE=$(mktemp -d); trap 'rm -r "$STAGE"' EXIT
  mkdir "$STAGE/debs"
  for entry in "${PATCHED[@]}"; do
    read -r name out script <<<"$entry"
    deb=$(ls -t "$out/${name}"_*+cappu*_arm64.deb 2>/dev/null | head -1 || true)
    [ -n "$deb" ] || die "no $name +cappu package in $out ($script)"
    sum=$(grep " $(basename "$deb")\$" "$out/SHA256SUMS") || die "$deb is not in $out/SHA256SUMS"
    (cd "$out" && sha256sum -c --quiet - <<<"$sum") >&2 || die "$deb does not match $out/SHA256SUMS"
    cp "$deb" "$STAGE/debs/"
    echo "$sum" >> "$STAGE/debs/SHA256SUMS"
    echo "apply-tuning: bundle with $(basename "$deb")" >&2
  done
  tar -cf - --owner=0 --group=0 --mode=go-w -C "$H" apply-tuning.sh files -C "$STAGE" debs
}

# --- the files and masks of files/tuning.list ----------------------------------------
BACKUP=/var/backups/cappu-tuning/$(date +%Y%m%d-%H%M%S)
CHANGED_SYSTEM_UNITS=0; CHANGED_SESSION=0; CHANGED_SYSCTL=0; CHANGED_SCHEMAS=0; CHANGED=()

put() {   # SOURCE DESTINATION
  local src=$H/files/$1 dst=$ROOT$2
  [ -f "$src" ] || die "files/$1 is missing"
  if [ -f "$dst" ] && cmp -s "$src" "$dst"; then say "unchanged  $2"; return; fi
  if [ -e "$dst" ]; then
    install -D -m 644 "$dst" "$ROOT$BACKUP$2"
    say "changed    $2 (the old one is in $BACKUP$2)"
  else
    say "added      $2"
  fi
  install -D -m 644 "$src" "$dst"
  CHANGED+=("$2")
  case $2 in
    /etc/systemd/system/*) CHANGED_SYSTEM_UNITS=1 ;;
    /etc/systemd/user/*|/etc/xdg/*) CHANGED_SESSION=1 ;;
    /etc/sysctl.d/*) CHANGED_SYSCTL=1 ;;
    /usr/share/glib-2.0/schemas/*) CHANGED_SCHEMAS=1 ;;
  esac
}

mask_user() {   # UNIT
  if [ "$(readlink "$ROOT/etc/systemd/user/$1" 2>/dev/null)" = /dev/null ]; then
    say "unchanged  user unit $1 masked"; return
  fi
  if [ -n "$ROOT" ]; then
    systemctl --root="$ROOT" --global mask "$1" </dev/null
  else
    systemctl --global mask "$1" </dev/null
  fi
  CHANGED+=("mask $1"); CHANGED_SESSION=1
  say "changed    user unit $1 masked for every user"
}

enable_user() {   # UNIT
  local r=()
  [ -n "$ROOT" ] && r=(--root="$ROOT")
  if [ "$(systemctl "${r[@]}" --global is-enabled "$1" 2>/dev/null)" = enabled ]; then
    say "unchanged  user unit $1 enabled"; return
  fi
  systemctl "${r[@]}" --global enable "$1" </dev/null
  CHANGED+=("enable $1"); CHANGED_SESSION=1
  say "changed    user unit $1 enabled for every user"
}

tuning_list() {
  grep -Ev '^[[:space:]]*(#|$)' "$H/files/tuning.list"
}

files_and_masks() {
  local kind a b
  while read -r kind a b; do
    case $kind in
      file) put "$a" "$b" ;;
      mask-user) mask_user "$a" ;;
      enable-user) enable_user "$a" ;;
      *) die "files/tuning.list: unknown entry '$kind'" ;;
    esac
  done < <(tuning_list)
}

# --- packages ---------------------------------------------------------------------------
# what files/apt-cappu-not-wanted.pref keeps out, as far as it is on this system
not_wanted_installed() {
  local p
  for p in $(sed -n 's/^Package: *//p' "$H/files/apt-cappu-not-wanted.pref"); do
    dpkg-query -W -f '${db:Status-Abbrev}' "$p" 2>/dev/null | grep -q '^[ir]' && echo "$p"
  done
  return 0
}

# The removal: the packages themselves, and the packages that only they needed (a new
# image never gets those either). Refused if apt would take anything else with them: a
# package that depends on one of them, or anything of the sound stack. Packages that were
# already unneeded before stay; they are not this script's business.
PURGE=()
plan_purge() {
  local targets direct before all p extra=()
  mapfile -t targets < <(not_wanted_installed)
  [ ${#targets[@]} -gt 0 ] || { say "unchanged  none of the unwanted packages is installed"; return; }
  direct=$(removed_by apt-get -s purge "${targets[@]}") || die "apt-get cannot remove ${targets[*]}; nothing changed"
  for p in $direct; do
    in_list "$p" "${targets[@]}" || die "removing ${targets[*]} would also remove $p, which depends on them; nothing changed"
  done
  before=$(removed_by apt-get -s autoremove) || die "apt-get -s autoremove failed; nothing changed"
  all=$(removed_by apt-get -s purge --autoremove "${targets[@]}") || die "apt-get cannot remove ${targets[*]}; nothing changed"
  for p in $all; do
    in_list "$p" "${targets[@]}" && continue
    grep -qx "$p" <<<"$before" && continue
    extra+=("$p")
  done
  for p in "${targets[@]}" "${extra[@]}"; do
    case $p in *pipewire*|*wireplumber*|*pulseaudio*|alsa*|libasound*) die "the removal would touch $p (sound); nothing changed" ;; esac
  done
  PURGE=("${targets[@]}" "${extra[@]}")
  say "to remove: ${targets[*]}${extra[*]:+ (and what only they needed: ${extra[*]})}"
}

INSTALL=()   # "name package version" of each patched package to install
plan_patched() {
  local entry name out script debs deb ver inst archive
  for entry in "${PATCHED[@]}"; do
    read -r name out script <<<"$entry"
    debs=("$H/debs/${name}"_*+cappu*_arm64.deb)
    [ -f "${debs[0]}" ] || die "no $name package in $H/debs (make the bundle on the host)"
    [ ${#debs[@]} = 1 ] || die "more than one $name package in $H/debs (${debs[*]##*/}): unpack the bundle into an empty directory; nothing changed"
    deb=${debs[0]}
    (cd "$H/debs" && grep " $(basename "$deb")\$" SHA256SUMS | sha256sum -c --quiet -) \
      || die "$deb does not match debs/SHA256SUMS"
    ver=$(dpkg-deb -f "$deb" Version) || die "cannot read $deb"
    inst=$(installed_version "$name")
    if [ "$inst" = "$ver" ]; then say "unchanged  $name $ver"; continue; fi
    # It must be built on the newest version Ubuntu has, or it would drop Ubuntu's later
    # fixes. A version check of the package itself does not show that: an Ubuntu update
    # of phoc 0.54.0-1 (0.54.0-1ubuntu0.1) sorts below 0.54.0-1+cappu1.
    archive=$(apt-cache madison "$name" | awk -F'|' '{gsub(/ /,"",$2); print $2}' | { grep -v '+cappu' || true; } | newest)
    if [ -n "$archive" ] && dpkg --compare-versions "$archive" gt "${ver%+cappu*}"; then
      die "Ubuntu has $name $archive, newer than ${ver%+cappu*} that $ver is built on: rebuild with $script VERSION=$archive; nothing changed"
    fi
    if [ -n "$inst" ] && ! dpkg --compare-versions "$ver" gt "$inst"; then
      die "$name $inst is installed, which is not older than $ver; nothing changed"
    fi
    INSTALL+=("$name $deb $ver")
    say "to install: $name $ver (now ${inst:-not installed})"
  done
}

packages() {
  local missing=() p
  if [ ${#PURGE[@]} -gt 0 ]; then
    "${APT[@]}" purge "${PURGE[@]}"
    CHANGED+=("removed ${PURGE[*]}")
    say "changed    removed ${PURGE[*]}"
  fi
  for p in linux-firmware-mediatek v4l-utils; do
    [ -n "$(installed_version $p)" ] || missing+=("$p")
  done
  if [ ${#missing[@]} -gt 0 ]; then
    "${APT[@]}" install --no-install-recommends "${missing[@]}"
    CHANGED+=("installed ${missing[*]}")
    say "changed    installed ${missing[*]}"
  else
    say "unchanged  linux-firmware-mediatek and v4l-utils installed"
  fi
  local entry name deb ver
  for entry in "${INSTALL[@]}"; do
    read -r name deb ver <<<"$entry"
    "${APT[@]}" install --no-install-recommends "$deb"
    [ "$(installed_version "$name")" = "$ver" ] || die "$name $ver did not install"
    # GStreamer's plugin registry of each user: built again at the next start
    [ "$name" = gstreamer1.0-plugins-good ] \
      && rm -f /home/*/.cache/gstreamer-1.0/registry.*.bin /root/.cache/gstreamer-1.0/registry.*.bin
    CHANGED+=("installed $name $ver")
    say "changed    installed $name $ver"
  done
  return 0
}

apply() {
  if [ -n "$ROOT" ]; then
    [ -d "$ROOT" ] || die "ROOT=$ROOT is not a directory"
    say "test run into $ROOT: files and masks only"
  else
    [ "$(id -u)" = 0 ] || die "run as root"
    grep -q '^ID=ubuntu' /etc/os-release || die "not an Ubuntu system"
  fi
  [ -f "$H/files/tuning.list" ] || die "no files/tuning.list beside this script"

  # first everything that can refuse, so that a refusal leaves the system as it was
  if [ -z "$ROOT" ]; then
    plan_patched
    plan_purge
  fi

  files_and_masks

  if [ -n "$ROOT" ]; then
    say "skipped (test run): systemctl daemon-reload, systemd-sysctl, glib-compile-schemas, apt-get purge of: $(sed -n 's/^Package: *//p' "$H/files/apt-cappu-not-wanted.pref")"
    say "skipped (test run): apt-get install linux-firmware-mediatek v4l-utils and the packages in debs/ ($(for e in "${PATCHED[@]}"; do printf '%s ' "${e%% *}"; done | sed 's/ $//'))"
  else
    if [ $CHANGED_SYSTEM_UNITS = 1 ]; then systemctl daemon-reload; say "changed    systemd reloaded its unit files"; fi
    # the kernel settings now, not only from the next boot
    if [ $CHANGED_SYSCTL = 1 ]; then /usr/lib/systemd/systemd-sysctl /etc/sysctl.d/60-cappu.conf; fi
    # GSettings defaults: new sessions read the compiled schemas
    if [ $CHANGED_SCHEMAS = 1 ]; then glib-compile-schemas /usr/share/glib-2.0/schemas; say "changed    GSettings schemas compiled again"; fi
    packages
  fi

  echo
  if [ ${#CHANGED[@]} = 0 ]; then say "nothing changed: the tuning was already in place"; return; fi
  say "changed: ${#CHANGED[@]} item(s)"
  [ -n "$ROOT" ] && return
  local next=() login=() c
  say "in effect now: hung_task_panic, hung_task_timeout_secs, softlockup_panic, panic_on_oops, swappiness, page-cluster = $(sysctl -n kernel.hung_task_panic kernel.hung_task_timeout_secs kernel.softlockup_panic kernel.panic_on_oops vm.swappiness vm.page-cluster 2>/dev/null | paste -sd' '); removed daemons are stopped; apt's jobs take the low priority at their next start"
  [ $CHANGED_SESSION = 1 ] && login+=("the session's units and autostart files (masked units, hidden autostart programs, no IBus in Phosh, the CPU floor)")
  in_list "removed ${PURGE[*]}" "${CHANGED[@]}" && login+=("no cellbroadcastd")
  for c in "${CHANGED[@]}"; do [[ $c == "installed phoc "* ]] && login+=("phoc ${c#installed phoc }"); done
  [ ${#login[@]} = 0 ] \
    || say "from the next login: $(printf '%s; ' "${login[@]}")(log out and in, or: systemctl stop gdm3 user@1000.service; systemctl start gdm3)"
  in_list /etc/systemd/zram-generator.conf "${CHANGED[@]}" && next+=("zram-generator.conf naming lz4")
  in_list /etc/systemd/system.conf.d/cappu.conf "${CHANGED[@]}" && next+=("systemd's boot status lines for errors only")
  in_list /etc/lvm/lvmlocal.conf "${CHANGED[@]}" \
    && next+=("LVM autoactivating only linux_root ($(ls /dev/mapper | grep -c '^cappu-los24' || true) of LineageOS 24's volumes are active now)")
  [ ${#next[@]} = 0 ] || say "from the next boot: $(printf '%s; ' "${next[@]}")"
  return 0
}

case "${1:-apply}" in
  bundle) bundle ;;
  apply) apply ;;
  *) die "usage: apply-tuning.sh [apply|bundle]" ;;
esac
