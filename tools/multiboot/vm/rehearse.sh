#!/bin/sh
# Rehearsal of the storage conversion, inside the guest. The disk has the tablet's size
# and partition table, and an ext4 file system with the features of LineageOS 19.1's
# userdata in partition 31.
NDIRS=${NDIRS:-150}
fail() { echo "REHEARSE: FAIL: $*"; exit 1; }
sums() { ( cd /mnt && find . -type f | sort | xargs sha256sum ) > $1; }
MODE=full
grep -q 'rehearse=fill' /proc/cmdline && MODE=fill
grep -q 'rehearse=verify' /proc/cmdline && MODE=verify
echo "REHEARSE: start ($MODE), $(uname -rm)"
[ -b /dev/mmcblk0p31 ] || { sleep 3; }
[ -b /dev/mmcblk0p31 ] || fail "no /dev/mmcblk0p31"
echo "REHEARSE: disk $(cat /sys/class/block/mmcblk0/size) sectors, p31 $(cat /sys/class/block/mmcblk0p31/size), p27 $(cat /sys/class/block/mmcblk0p27/size)"
dumpe2fs -h /dev/mmcblk0p31 2>/dev/null | grep -E 'features|Block count|Inode count'
mkdir -p /mnt /mnt2

if grep -q 'rehearse=localprep' /proc/cmdline; then
	# image files for the helper's older standalone mode (android-boot-local.conf)
	mount -t ext4 /dev/mmcblk0p31 /mnt || fail "mount p31"
	mkdir -p /mnt/los24
	for f in system vendor; do
		dd if=/dev/zero of=/mnt/los24/$f.img bs=1M count=8 2>/dev/null
		echo "this is $f.img" | dd of=/mnt/los24/$f.img conv=notrunc 2>/dev/null
	done
	rm -f /mnt/los24/userdata.img /mnt/los24/metadata.img /mnt/los24/misc.img
	umount /mnt
	echo "REHEARSE: PASS (localprep)"
	exit 0
fi

if [ $MODE = verify ]; then
	# after a conversion driven from the host: the data against the list saved in it
	mount -t ext4 -o ro /dev/mmcblk0p31 /mnt || fail "mount p31"
	( cd /mnt && find . -type f ! -name sums.before | sort | xargs sha256sum ) > /tmp/sums.after
	cmp /mnt/sums.before /tmp/sums.after || fail "file contents differ"
	echo "REHEARSE: all $(wc -l < /tmp/sums.after) files identical"
	df -m /mnt | tail -1
	umount /mnt
	e2fsck -f -n /dev/mmcblk0p31 > /tmp/fsck.out 2>&1; r=$?
	tail -2 /tmp/fsck.out
	[ $r -eq 0 ] || fail "e2fsck exit $r"
	echo "REHEARSE: p31 $(cat /sys/class/block/mmcblk0p31/size) sectors, p27 $(cat /sys/class/block/mmcblk0p27/size) sectors"
	lvm lvs cappu || fail "no volumes"
	lvm vgchange -ay cappu || fail "vgchange -ay"
	for v in los24_system los24_vendor los24_data los24_metadata los24_misc; do
		echo "this is $v" | dd of=/dev/mapper/cappu-$v 2>/dev/null || fail "write $v"
	done
	lvm lvcreate -y -L 64M -n linux_root cappu || fail "lvcreate linux_root"
	/bin/mke2fs -q -F -t ext4 /dev/mapper/cappu-linux_root || fail "mke2fs"
	mount -t ext4 /dev/mapper/cappu-linux_root /mnt2 || fail "mount linux_root"
	mkdir /mnt2/sbin /mnt2/dev /mnt2/proc /mnt2/sys
	cp /fake-init /mnt2/sbin/init
	umount /mnt2
	sync
	lvm vgchange -an cappu || fail "vgchange -an"
	echo "REHEARSE: PASS (verify)"
	exit 0
fi

echo "REHEARSE: 1. filling the data file system ($NDIRS directories)"
mount -t ext4 /dev/mmcblk0p31 /mnt || fail "mount p31"
i=0
while [ $i -lt $NDIRS ]; do
	mkdir /mnt/d$i
	dd if=/dev/urandom of=/mnt/d$i/a bs=1M count=6 2>/dev/null
	dd if=/dev/urandom of=/mnt/d$i/b bs=4k count=300 2>/dev/null
	i=$((i+1))
done
sync
sums /tmp/sums.before
echo "REHEARSE: $(wc -l < /tmp/sums.before) files, list hash $(sha256sum < /tmp/sums.before)"
df -m /mnt | tail -1
[ $MODE = fill ] && cp /tmp/sums.before /mnt/sums.before
umount /mnt || fail "umount"
# how far out the data reaches: the last block group that holds file blocks
echo "REHEARSE: block groups with data beyond the new end (group 96 on): $(dumpe2fs /dev/mmcblk0p31 2>/dev/null | awk '/^Group/ {g=$2+0} /free blocks,/ { if (g >= 96 && $1+0 < 32000) n++ } END {print n+0}')"

[ $MODE = fill ] && { sync; echo "REHEARSE: PASS (fill)"; exit 0; }

export KEEP_MIB=12288 G=/gpt H=/bin/cappu-helper
echo "REHEARSE: 2. a table write before the shrink must be refused"
/bin/cappu-helper gptwrite /dev/mmcblk0 /gpt/pgpt-first34.bin /gpt/sgpt-last33.bin write
[ $? -ne 0 ] || fail "gptwrite accepted a table that cuts the file system"
dd if=/dev/mmcblk0 bs=512 count=34 2>/dev/null | cmp - /gpt-orig/pgpt-first34.bin || fail "the table changed"
echo "REHEARSE: refused, table unchanged"

echo "REHEARSE: 3. check"; sh /convert.sh check || fail "check stage"
echo "REHEARSE: 4. shrink"; sh /convert.sh shrink || fail "shrink stage"
echo "REHEARSE: 5. gpt"; sh /convert.sh gpt || fail "gpt stage"
echo "REHEARSE: after: p31 $(cat /sys/class/block/mmcblk0p31/size) sectors, p27 $(cat /sys/class/block/mmcblk0p27/size) sectors"
echo "REHEARSE: 6. lvm"; sh /convert.sh lvm || fail "lvm stage"

echo "REHEARSE: 7. marking the volumes, making a Linux root"
for v in los24_system los24_vendor los24_data los24_metadata los24_misc; do
	echo "this is $v" | dd of=/dev/mapper/cappu-$v 2>/dev/null || fail "write $v"
done
lvm lvcreate -y -L 64M -n linux_root cappu || fail "lvcreate linux_root"
/bin/mke2fs -q -F -t ext4 /dev/mapper/cappu-linux_root || fail "mke2fs"
mount -t ext4 /dev/mapper/cappu-linux_root /mnt2 || fail "mount linux_root"
mkdir /mnt2/sbin /mnt2/dev /mnt2/proc /mnt2/sys
cp /fake-init /mnt2/sbin/init
umount /mnt2
sync
lvm vgchange -an cappu || fail "vgchange -an"

echo "REHEARSE: 8. the data after the conversion"
mount -t ext4 -o ro /dev/mmcblk0p31 /mnt || fail "mount p31 after"
sums /tmp/sums.after
cmp /tmp/sums.before /tmp/sums.after || fail "file contents differ"
echo "REHEARSE: all $(wc -l < /tmp/sums.after) files identical"
df -m /mnt | tail -1
umount /mnt
e2fsck -f -n /dev/mmcblk0p31 > /tmp/fsck.out 2>&1; r=$?
tail -2 /tmp/fsck.out
[ $r -eq 0 ] || fail "final e2fsck exit $r"
echo "REHEARSE: PASS"
