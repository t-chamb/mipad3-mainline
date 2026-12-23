#!/bin/bash
# ubuntu-write-vendor.sh IMAGE: ubuntu-write-volume.sh los24_vendor IMAGE (the vendor image
# from Ubuntu on the tablet; see that script).
exec "$(dirname "$(readlink -f "$0")")/ubuntu-write-volume.sh" los24_vendor "${1:?raw vendor image}"
