#!/system/bin/sh
# Runs on the tablet (root): sets up the kernel trace used by hangwatch.sh and by the
# job tests. Everything that can keep a GPU job from finishing leaves an event: the
# scheduler, the fences, the GPU's interrupt and its thread, GPU power transitions,
# display commits, and which task ran where.
# usage: gputrace-setup.sh [BUFFER_KB_PER_CPU] [lean]
#   lean: without task switches, interrupts, clocks and regulators, so that the buffer
#   reaches back many minutes (for a hang that is only noticed a minute later)
T=/sys/kernel/tracing
[ -d $T/events ] || mount -t tracefs tracefs $T
mount -t debugfs debugfs /sys/kernel/debug 2>/dev/null
echo 0 > $T/tracing_on
echo > $T/trace
echo ${1:-16384} > $T/buffer_size_kb
echo 0 > $T/events/enable
echo 1 > $T/events/gpu_scheduler/enable
echo 1 > $T/events/pvr/enable 2>/dev/null
for e in dma_fence_init dma_fence_signaled dma_fence_enable_signal; do echo 1 > $T/events/dma_fence/$e/enable; done
echo 1 > $T/events/drm/enable
if [ "$2" != lean ]; then
	echo 1 > $T/events/irq/irq_handler_entry/enable
	echo 1 > $T/events/sched/sched_switch/enable
	echo 1 > $T/events/sched/sched_wakeup/enable
	for e in clk_enable clk_disable clk_set_rate clk_set_parent; do echo 1 > $T/events/clk/$e/enable 2>/dev/null; done
	for e in regulator_enable regulator_disable regulator_set_voltage; do echo 1 > $T/events/regulator/$e/enable 2>/dev/null; done
fi
echo 0 > $T/events/kprobes/enable 2>/dev/null
echo > $T/kprobe_events 2>/dev/null
K="pvr_device_irq_thread_handler pvr_fwccb_process pvr_cccb_send_kccb_kick pvr_kccb_send_cmd_reserved_powered pvr_queue_run_job"
[ "$2" = lean ] && K=
for f in pvr_power_device_resume pvr_power_device_suspend $K \
	 drm_atomic_helper_commit drm_atomic_helper_wait_for_fences drm_atomic_helper_commit_tail_rpm \
	 drm_crtc_commit_wait mtk_crtc_atomic_enable mtk_crtc_atomic_disable; do
	echo "p:$f $f" >> $T/kprobe_events 2>/dev/null
done
echo "r:wait_for_fences_ret drm_atomic_helper_wait_for_fences ret=\$retval" >> $T/kprobe_events 2>/dev/null
echo 1 > $T/events/kprobes/enable
# the firmware's own record of a hardware lockup and recovery, if there is one
echo 0x400 > /sys/kernel/debug/dri/0/pvr_fw/trace_mask 2>/dev/null
echo 1 > $T/tracing_on
