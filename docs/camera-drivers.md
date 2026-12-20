# Camera drivers for the MT8173/MT8176 in the Xiaomi Mi Pad 3: design rationale

This document gives the reasoning behind the mainline drivers for the camera path of the tablet:
why each driver is shaped as it is, which behaviour of the stock software each decision follows,
the rules, the limits, and what is still unknown. The path is sensor, CSI-2 receiver (analog PHY
plus the NCSI2 block of the sensor interface), seninf mux, CAMSV, memory.

| part | code | binding | Kconfig symbol |
|---|---|---|---|
| CSI-2 receiver analog PHY | `drivers/phy/mediatek/phy-mtk-mipi-csi-mt8173.c`, `phy-mtk-mipi-csi-mt8173-reg.h` | `phy/mediatek,mt8173-mipi-csi-rx-phy.yaml` | `PHY_MTK_MIPI_CSI_MT8173` |
| sensor interface (seninf) | `drivers/media/platform/mediatek/seninf-mt8173/` (`mtk_seninf.c`, `mtk_seninf_regs.h`) | `media/mediatek,mt8173-seninf.yaml` | `VIDEO_MEDIATEK_SENINF_MT8173` |
| CAMSV capture unit | `drivers/media/platform/mediatek/camsv-mt8173/` (`mtk_camsv.c`, `mtk_camsv_regs.h`) | `media/mediatek,mt8173-camsv.yaml` | `VIDEO_MEDIATEK_CAMSV_MT8173` |
| S5K3L8 (rear sensor) | `drivers/media/i2c/s5k3l8.c` | `media/i2c/samsung,s5k3l8.yaml` | `VIDEO_S5K3L8` |
| S5K5E8 (front sensor) | `drivers/media/i2c/s5k5e8.c` | `media/i2c/samsung,s5k5e8.yaml` | `VIDEO_S5K5E8` |
| device tree | `arch/arm64/boot/dts/mediatek/mt8173.dtsi`, `mt8176-xiaomi-cappu.dts` | | |

Terms used throughout:

- Stock: the software the tablet shipped with. The register programming was read out of its
  camera HAL libraries (`libcam.halsensor.so`, `libimageio.so`, `libimageio_plat_drv.so`,
  `libcamdrv.so`, `libcam.iopipe.so`) and out of MediaTek's GPL kernel. Stock runs the sensors
  into pass 1 of the ISP and never streams through CAMSV on this tablet, so no CAMSV value had
  been seen running before these drivers.
- Vendor tree: MediaTek's GPL kernel sources for the tablet. Files are named relative to it.
- Register reference: `docs/camera-mt8173-registers.md`, the register tables and stock sequences
  these drivers were written from.
- Known, inferred, unknown: a name or value is known when a GPL source, a public driver or a log
  string of a stock library names it, inferred when it follows from how stock uses it, and unknown
  when it is a constant with no visible meaning. Stock constants of unknown meaning are copied.

Hardware status: the drivers ran on the tablet on 2026-11-27 (kernel 7.4-rc3). Both sensors
capture at 30 frames per second: the S5K3L8 at 2048x1536 and at 4208x3120 (two pixels per clock),
the S5K5E8 at 2592x1944, and both at once. The sensors' colour bars come out right: Bayer order
GRBG, black level 64, full 10-bit range. Each section below ends with what that test confirmed,
what changed because of it and what is still untested.

## MIPI CSI-2 receiver analog PHY

`phy-mtk-mipi-csi-mt8173.c` powers the analog block of one CSI-2 port up and down. The MT8173 has
three blocks: CSI0 at 0x10217000, CSI1 at 0x10218000, CSI2 at 0x10219000. The MT8365 CSI PHY that
mainline already has (`phy-mtk-mipi-csi-0-5.c`) is a different generation and does not match.
Kconfig: `PHY_MTK_MIPI_CSI_MT8173`, tristate, depends on `ARCH_MEDIATEK || COMPILE_TEST` and `OF`,
selects `GENERIC_PHY`; the module is `phy-mtk-mipi-csi-mt8173`.

### Interface for the seninf driver

- Compatible `mediatek,mt8173-mipi-csi-rx-phy`, one node per analog block, `#phy-cells = <0>`,
  `of_phy_simple_xlate`. Only `phy_power_on` and `phy_power_off` exist; there is no `phy_init`
  and no `phy_configure`.
- `num-lanes` is required and is the number of data lanes of the block: 4 for CSI0 and CSI1, 2
  for CSI2. The lane registers written are the clock lane plus `num-lanes` (A+0x00..A+0x10, or
  A+0x00..A+0x08). It is not the lane count of the sensor: CSI1 with the 2-lane S5K5E8 still has
  `num-lanes = <4>`, because stock writes all five lane registers for it.
- The generic PHY core counts power_on and power_off, so seninf may call them once per stream
  start and stop.
- The HS-RX offset calibration that stock runs right after power-up uses registers of the seninf
  block (S+0x3D8, S+0x338, S+0x33C, S+0x344, S+0x348 for CSI0), so the seninf driver does it,
  after `phy_power_on`. Before `phy_power_off` seninf must clear NCSI2_CTL [4:0] (S+0x3A0). The
  stock power-down order is S+0x3A0 &= ~0x1F, S+0x360 &= ~0x1F, then the analog part.
- Stock powers CSI0 and CSI1 down before bringing one up (`HalSensor::seninfControl`), so the
  ORs into the lane registers start from 0. With the PHY framework the seninf driver only has to
  keep power_on and power_off balanced. Before the first `phy_power_on` after boot the analog
  registers hold their reset values or whatever the bootloader left; neither is known.

### Sequences

A is the base of the block, L the lane registers A+0x00 .. A+4*`num-lanes`.

Power on:

1. A+0x4C &= ~0x01041041; A+0x50 &= ~0x01041041 (pads to MIPI)
2. L |= 0x8, ascending: clock lane, then data lanes 0..n-1 (lane input select)
3. A+0x24 |= 0x1 (band-gap); fsleep(30)
4. A+0x20 |= 0x3 (LDO core); fsleep(1)
5. L |= 0x1 (lane LDOs)

Power off, without delays, as stock:

1. A+0x24 &= ~0x1
2. A+0x20 &= ~0x1 (bit 1 stays set, as stock leaves it)
3. L &= ~0x1
4. A+0x4C |= 0x01041041; A+0x50 |= 0x01041041
5. L &= ~0x8

The stock function for CSI2 (`SeninfDrvImp::setSeninf3NCSI2`) touches the lane registers +0x00,
+0x04 and +0x08 only, in the enable and in the disable branch, and still writes both pad registers
0x4C and 0x50 with the full 0x01041041 mask. The pad step therefore does not depend on the lane
count.

### Register fields

| offset | name in the header | bits | inferred meaning |
|---|---|---|---|
| 0x00 + 4*n | `MIPI_RX_ANA_LANE(n)` (0 clock lane, 1.. data lanes) | 0 `RG_CSI_LANE_LDO_EN` | lane LDO output enable |
| | | 3 `RG_CSI_LANE_MIPI_SEL` | lane input select: MIPI receiver |
| 0x20 | `MIPI_RX_ANA20` | 0 `RG_CSI_LDO_CORE_EN` | bias / LDO core enable |
| | | 1 `RG_CSI_LDO_CORE_AUX` | set together with bit 0; unknown, stock never clears it |
| 0x24 | `MIPI_RX_ANA24` | 0 `RG_CSI_BG_EN` | band-gap enable |
| 0x4C, 0x50 | `MIPI_RX_ANA4C`, `MIPI_RX_ANA50` | 0, 6, 12, 18, 24 `RG_CSI_PAD_GPIO_MODE` (0x01041041) | pad mode, five pads per register: set = GPIO or parallel camera, clear = MIPI |

All of these meanings are inferred from the order in which stock writes the registers and from
symmetry. None is public.

### Choices and unknowns

- The number of lane registers comes from `num-lanes` (enum 2, 4), the same property name and
  meaning as in the existing `mediatek,mt8365-csi-rx` binding, in place of an index property with
  match data.
- No clocks, power domain or resets. Stock user space pokes the block without enabling anything
  for it in particular; by then the ISP power domain and the imgsys clocks are on. Whether the
  analog block needs a clock of its own is unknown. The seninf driver brings up its own domain
  and clocks before it calls `phy_power_on`, which covers that case if it matters.
- Delays: stock has usleep(30) and usleep(1); `fsleep()` gives at least that.
- Probe touches no register. The pads of CSI1 (SoC pins 47..56) are shared with GPIO and the
  parallel camera interface; power_off returns them to GPIO mode exactly as stock does. There is
  no pinctrl function for MIPI on these pads: they are switched by A+0x4C and A+0x50 only.
- The deskew delay fields (lane register bits 20..28) are not used, because stock never calls its
  deskew routine. The header does not define them.

### Hardware status

CSI0 with four data lanes and CSI1 with two carried the two sensors at 30 frames per second on
2026-11-27, with the sequences above. The test led to no change in this driver. Not tested: the
CSI2 block, which has no sensor on this board and is never powered. Still not isolated: whether
the analog block needs a clock, since seninf always has the ISP domain and its clocks on while a
PHY is powered.

## Sensor interface (seninf)

`mtk_seninf.c` (module `mtk-seninf-mt8173`) covers the three CSI-2 receivers (NCSI2) with their
offset calibration, the four muxes that feed the capture units, and the sensor master clocks
(MCLK). It also owns the media device. Kconfig: `VIDEO_MEDIATEK_SENINF_MT8173`, tristate, depends
on `V4L_PLATFORM_DRIVERS`, `VIDEO_DEV`, `ARCH_MEDIATEK || COMPILE_TEST`, `OF`, `PM`, `COMMON_CLK`;
selects `GENERIC_PHY`, `MEDIA_CONTROLLER`, `VIDEO_V4L2_SUBDEV_API`, `V4L2_FWNODE`. At run time it
needs the PHY driver (`PHY_MTK_MIPI_CSI_MT8173`). There is no dt-bindings clock header for the
MCLK indices; 0, 1 and 2 are plain numbers.

Addresses: S is the seninf base, 0x15008000. Offsets are given for SENINF1 (CSI0); SENINF2 (CSI1)
is +0x400, SENINF3 (CSI2) +0x800, SENINF4 +0xC00. SENINF4 has no CSI-2 receiver. The header
`mtk_seninf_regs.h` gives the same registers relative to the per-port block at 0x100 + 0x400*n,
so its offsets are 0x100 lower.

### Media graph and the interface for the other drivers

- The media device is owned here: model `mt8173-camera`, v4l2_device name `mtk-seninf`. It is
  registered in the notifier's `complete()`, after `v4l2_device_register_subdev_nodes()`. The
  subdev is named `mtk-seninf`, function `MEDIA_ENT_F_VID_IF_BRIDGE`.
- Pads 0..2 are sinks for CSI0..CSI2 (DT port@0..2), pads 3..6 are sources for mux 1..mux 4 (DT
  port@3..6). The pad index is the DT port number; the entity's `get_fwnode_pad` is
  `v4l2_subdev_get_fwnode_pad_1_to_1`.
- Notifier: one connection per connected endpoint on port@0..6, matched on the remote endpoint
  (`v4l2_async_nf_add_fwnode_remote`). Empty ports carry no endpoint, so the driver walks
  endpoints, not ports. In `bound()`:
  - a sensor (port 0..2) is linked from its source pad (`media_entity_get_fwnode_pad` on the
    sensor's endpoint) to seninf pad <port>, enabled and mutable. A second link to the same sink
    pad is created disabled, and `link_setup` refuses to enable two links on one sink pad
    (-EBUSY);
  - a capture unit (port 3..6) is linked from seninf pad <port> to its sink pad
    (`media_entity_get_fwnode_pad` on the camsv endpoint with `MEDIA_PAD_FL_SINK`, which is pad
    0), enabled and immutable.
- A capture unit starts its input with `v4l2_subdev_enable_streams(seninf_sd, 5 or 6,
  BIT_ULL(0))` and stops it with the disable counterpart. seninf is not streams-aware (no
  `V4L2_SUBDEV_FL_STREAMS`).
- Formats: the sink pads accept the four RAW10 Bayer codes (default `SGRBG10_1X10`, 2048x1536),
  field NONE, colourspace RAW. Widths are even, 2..32766; heights 1..8191. These limits are the
  field widths of the TG grab registers of the capture units; the limits of seninf itself are
  unknown. Source pads are read-only and mirror the routed sink. `set_fmt` on a sink in use
  returns -EBUSY for the active state (see "Two-pixel mode" for when a sink counts as in use).
  `enable_streams` refuses with -EPIPE if no CSI input is routed to the mux or if the format of
  the mux pad differs from that of its sink.
- MCLK provider: `#clock-cells = <1>`; 0 is MCLK1 (TG1 registers S+0x200 / S+0x204, pad 41
  CMMCLK), 1 is MCLK2 (S+0x600 / S+0x604, pad 39 CM2MCLK), 2 is MCLK3 (S+0xA00 / S+0xA04, pad
  unknown). The clocks are named `<dev_name>-mclk1..3`, with `camtg` (by `fw_name`) as parent.
  A sensor node has `clocks = <&seninf 0>` and `assigned-clock-rates = <24000000>`.
- `get_mbus_config` on the mux pads reports how many pixels per clock the mux sends. See
  "Two-pixel mode".

### Routing rule

The media graph has no association of a sink pad with a source pad, so the driver needs a rule.
`mtk_seninf_route()` implements it:

- the n-th source pad that has a capture unit attached takes the n-th sink pad that has an
  enabled link. Two sensors on CSI0 and CSI1 feed mux 3 (camsv0) and mux 4 (camsv1) in that
  order; a single sensor feeds mux 3 alone. In the SoC device tree only port@5 and port@6 have
  capture units; mux 1 and mux 2 stay unconnected and are never routed;
- a mux for which no sink is left is not routed. The media pipeline of one sensor then does not
  reach the idle capture unit, and starting it does not validate that unit's links;
- a streaming mux keeps the route it was started with. Link changes on other pads cannot move
  it.

`has_pad_interdep()` reports only the routed sink and source pair as dependent, so two CAMSV
pipelines can run at the same time over the one seninf entity without the media pipeline code
seeing a conflict. Each CSI port has a user count: the PHY, NCSI2 and the sensor stream are
started by the first mux that uses the port and stopped by the last.

### Stream start

Per mux, in this order. It is the stock order of `HalSensor::seninfControl` (mux control, port
control, NCSI2, top mux) with the stock order inside the NCSI2 function.

1. Before any register access: look up the route, compare the formats, decide the pixel mode
   (see "Two-pixel mode"); then `pm_runtime_resume_and_get`.
2. SENINFm_MUX_CTRL (S+0x120 for mux 1, m = consumer mux): keep bits 30, 11 and [7:0] as found
   (stock read-modify-writes the register), set MUX_EN, FIFO_FULL_WR_EN 1, FLUSH 0x3B, PUSH 0x3F,
   SRC_SEL 8, both sync polarities 0, PIX_SEL per pixel mode. The bits written are 0x9EFF8000 for
   one pixel per clock and 0x9EFF8100 for two. Both sensors report active-low syncs and stock
   turns that into polarity arguments of 0.
3. First user of the CSI port only: `pre_streamon` on the sensor
   (`V4L2_SUBDEV_PRE_STREAMON_FL_MANUAL_LP`; a sensor without the operation is accepted). Stock
   powers the sensor and writes its init table, which leaves it in standby, before the receiver
   and its offset calibration come up.
4. First user: SENINFn_CTRL (S+0x100): EN, SRC_SEL 8 (NCSI2), PAD2CAM_DATA_SEL 0. Stock selects
   the NCSI2 source before the receiver comes up and again after the calibration; so does the
   driver (step 7).
5. First user: `phy_power_on()` (the PHY driver's power-on sequence).
6. First user: calibration. HSRX_DBG (S+0x3D8) |= 0x10, 0x1, 0x2, 0x4, 0x8, one write each;
   CON38 (S+0x338) |= 1 and CON3C (S+0x33C) = 0x1541 (not on CSI1); CON38 |= 4; fsleep(500);
   read CON44 (S+0x344) and CON48 (S+0x348), `dev_warn` if (CON44 & 0x10001) == 0 or
   (CON48 & 0x101) == 0 (stock logs the failure and continues), `dev_dbg` otherwise;
   CON38 &= ~1 (not on CSI1); HSRX_DBG bits cleared in the same order. On CSI2 the same five
   HSRX_DBG bits are written, as the stock function does, although only two data lanes exist.
7. First user: SENINFn_CTRL again, as in step 4.
8. First user: NCSI2_CTL (S+0x3A0) &= ~(bit 7 | [4:0]): manual settle mode, and the lane enables
   start from 0 as they do after stock's power-down.
9. First user: NCSI2_LNRD_TIMING (S+0x3A8) = (85 * factor / 1000) << 8, with factor 400 on CSI0
   and 346 on CSI1 and CSI2: 0x2200 and 0x1D00. The settle time of 85 ns is a constant
   (`MTK_SENINF_SETTLE_NS`), the stock value for every mode of both sensors; the link frequency
   is not read.
10. First user: NCSI2_CTL |= ((1 << lanes) - 1) | BIT(4) | ED_SEL (bit 16) | bit 26: 0x0401001F
    for 4 lanes, 0x04010013 for 2. The lane count comes from `data-lanes` of the sink endpoint.
    ED_SEL is the packet header (ECC) order, 1 for both sensors.
11. First user: NCSI2_INT_EN (S+0x3B0) = 0x80007FFF.
12. First user: NCSI2_DGB_SEL (S+0x3B8) = 0x12. This is not in the stock enable path. It is the
    debug select value of stock's (uncalled) deskew code and makes NCSI2_DBG_PORT (S+0x3BC)
    change with the traffic.
13. First user: SENINFn_MUX_CTRL of the CSI port: read once, write v | 3, write v & ~3 (mux and
    IRQ reset pulse, no delay).
14. If the consumer is mux 3 and the data come from another port: SENINF3_CTRL = EN, SRC_SEL 8,
    PAD2CAM_DATA_SEL 0. Whether SENINFn_CTRL also qualifies mux n is unknown; stock's
    virtual-channel path programs the CTRL whose number matches the consumer mux, so the driver
    does it for mux 3 as a precaution (CSI2 is unused on this board). SENINF4 has no CSI-2
    receiver and stock never selects NCSI2 on it, so SENINF4_CTRL is left alone for mux 4.
15. SENINF_TOP_MUX_CTRL (S+0x008): keep [15:0], write [31:16] as 0 (the stock function does),
    nibble m-1 = port (0 CSI0, 1 CSI1, 2 CSI2).
16. Pulse SENINFm_MUX_CTRL [1:0] of the consumer mux. Stock pulses only the mux of the NCSI2
    port; with CAMSV the consumer mux is another one, so it is pulsed as well.
17. First user: `v4l2_subdev_enable_streams()` on the sensor.

### Stream stop, runtime PM

Per mux. The last user of the port stops the sensor (`disable_streams`), clears NCSI2_CTL [4:0],
clears [4:0] of the old CSI2 receiver's CTRL (S+0x360, per port), calls `phy_power_off` (the
stock order) and then `post_streamoff` on the sensor. The muxes, TOP_MUX and CTRL are left as
stock leaves them; MUX_EN stays set. Then `pm_runtime_put`. A sensor that is unbound while it
streams is stopped in the notifier's `unbind()`.

Runtime resume enables the bulk clocks (`cam_smi`, `cam_cam`, `sen_tg`, `sen_cam`, `camtg`) and
writes the stock init state: MUX_EN on all four muxes, SENINF_EN on SENINF1..3. Runtime suspend
turns the clocks off. The power domain comes from the device tree (genpd).
`DEFINE_RUNTIME_DEV_PM_OPS` makes system sleep a forced runtime suspend and resume; a stream
running across system suspend is not restored (and the CAMSV driver refuses to suspend while
streaming).

### MCLK

MCLKn uses the TG registers of SENINFn: rate = camtg / (CLKCNT + 1).

- prepare: `pm_runtime_resume_and_get`; PH_CNT |= PCEN (bit 31); TOP_CTRL |= bits 10 and 11;
  SEN_CK: CLKCNT = div - 1, CLKRS = 0, CLKFL = max(1, div / 2); PH_CNT: TGCLK_SEL [1:0] = 1,
  CLKFL_POL (bit 2) = (~CLKCNT) & 1, PAD_PCLK_INV (bit 6) = 0, CLKPOL (bit 28) = 0; fsleep(100).
  For 24 MHz from 48 MHz: SEN_CK = 0x00010001, PH_CNT = 0x80000001, and 0xA0000001 once enabled.
- enable: PH_CNT |= bit 29; disable: PH_CNT &= ~bit 29. Both are MMIO under a spinlock and safe
  in atomic context.
- unprepare: PH_CNT &= ~PCEN, SEN_CK CLKFL = 0, `pm_runtime_put`. Stock clears CLKFL only for
  MCLK1; the driver does it for all three, since prepare rewrites it.
- rate: parent / div, div = clamp(parent / rate to the nearest integer, 1, 16); 16 is the cap of
  the stock `HalSensor::setTgPhase`. No `CLK_SET_RATE_PARENT`: camtg stays at the DT-assigned
  univpll_d26, 48 MHz. `set_rate` on an unprepared clock only stores the divider; on a prepared
  one it rewrites SEN_CK and PH_CNT.
- Stock user space programs PCEN and the divider first, and the stock kernel sets bit 29 as the
  last step of the sensor power list. Which of bit 31 and bit 29 gates the pad is unknown; a
  prepared and enabled clock has both set.
- Names of the PH_CNT fields other than bit 29 are recalled from sibling SoCs, not verified.
  TGCLK_SEL = 1 is a stock constant of unknown meaning.

### Probe order

The driver structure is allocated with `kzalloc` and freed by the release callback of the
v4l2_device, because the video nodes of the CAMSV driver and the subdev nodes hold references to
the v4l2_device and may outlive the unbinding of seninf.

Order: v4l2_device and media device, ioremap, `devm_clk_bulk_get`, endpoints with `devm_phy_get`,
subdev, MCLK provider, notifier, `pm_runtime_enable`, debugfs. Everything that can defer comes
before the MCLK provider, so a sensor never gets hold of an MCLK whose provider then goes away
with a deferred probe. Runtime PM is enabled last; until then MCLK prepare returns
-EPROBE_DEFER, which covers a sensor that asks for its clock in that window.

The PHY of a port is fetched only if the port has an endpoint.

### Observables

- debugfs `<dev_name>/status` (for example `15008000.seninf/status`) prints "powered off" unless
  the device is runtime-active and in use (`pm_runtime_get_if_in_use`; it never powers the
  device up itself). Lines: TOP_CTRL, TOP_MUX_CTRL; per CSI port CTRL, CAL_CON44, CAL_CON48,
  NCSI2_CTL, NCSI2_LNRD_TIMING, NCSI2_INT_EN, NCSI2_INT_STATUS, NCSI2_DBG_PORT; per mux MUX_CTRL
  and MUX_INT (SENINFn_INT); per MCLK TG_PH_CNT and TG_SEN_CK.
- debugfs `<dev_name>/regs` dumps every word of the top, mux, TG and NCSI2 windows while the
  device is powered. It was added during the hardware test and is a bring-up aid, not meant for
  upstream.
- SENINFn_INT may clear on read (unknown). NCSI2_INT_STATUS is write-1-to-clear and the driver
  never clears it.
- With a sensor streaming the expected state is: CAL_CON44 & 0x10001 != 0, CAL_CON48 & 0x101
  != 0, NCSI2_INT_STATUS & 0xFB8 == 0, bits 0..6 of the consumer mux's MUX_INT == 0, DBG_PORT
  changing between reads.
- `dev_dbg` (dynamic debug, module `mtk_seninf_mt8173`): calibration status, lane count and
  settle count per stream start, the route and pixel mode of each mux, bound subdevs. `dev_warn`
  on a failed calibration.

### Device tree constraints

`data-lanes` must be <1 2 ..> in order and without polarity inversion: the receiver has no lane
swap or polarity control that stock ever programs (MIPI_RX_CON24, S+0x324, is never written).
CSI2 (port@2) accepts at most 2 lanes. One endpoint per CSI port. The binding requires all three
`phys` and `phy-names` entries in the SoC file, although the driver fetches a PHY only for a port
with an endpoint.

### Choices, deviations, unknowns

- Mux disable on stream-off: none. Stock never clears MUX_EN or the top mux.
- The old CSI2 receiver's CTRL is cleared on power-down at the per-port offset (S+0x360, S+0x760,
  S+0xB60). Stock's function for CSI1 clears S+0x360, a slip in the vendor code.
- The calibration result is only reported, which is what stock does. Whether the calibration is
  needed at all is unknown, as is the reason why stock skips the software control (CON38 bit 0,
  CON3C) on CSI1.
- ED_SEL is fixed at 1 (`SensorPacketECCOrder` of both sensors). NCSI2_CTL bit 26, CON3C =
  0x1541, INT_EN = 0x80007FFF, the FIFO values 0x3B and 0x3F, TGCLK_SEL = 1 and DGB_SEL = 0x12
  are stock constants of unknown meaning. The settle factors 400 and 346 are stock's per-port
  scales; why they differ is unknown.
- Width and height limits of seninf are unknown; the TG grab field widths of the capture units
  are used.
- System sleep while streaming is not handled beyond the clocks.

### Hardware status

Confirmed on 2026-11-27: the receiver, calibration and mux programming above carry the S5K3L8 on
CSI0 (4 lanes) and the S5K5E8 on CSI1 (2 lanes) at 30 frames per second, one at a time and both
at once, with mux 3 feeding the first CAMSV unit and mux 4 the second. The MCLK provider supplies
24 MHz to both sensors. Observations from that test:

- NCSI2_INT_STATUS reads 0x1004 while streaming cleanly: bit 2 (ECC, no error) and bit 12 (frame
  start), consistent with the error mask 0xFB8.
- SENINFn_MUX_CTRL resets to 0x86DF0080, with bit 7 set. Stock leaves bit 7 alone and so does the
  driver; streaming works with it set. The values 0x9EFF8000 and 0x9EFF8100 above are the bits
  the driver writes, not what the register reads back.

Not tested, or not recorded: CSI2; MCLK3; rates other than 24 MHz; a calibration that fails; a
sensor feeding mux 1 or mux 2; whether the SENINF3_CTRL write of step 14 is needed; the values of
the calibration status registers on this hardware.

## CAMSV capture unit

`mtk_camsv.c` (module `mtk-camsv-mt8173`) drives one CAMSV unit per device tree node. A unit takes
the pixel stream of one seninf mux, cuts it with its own timing generator (TG) and writes it to
memory through the IMGO_SV DMA, with no image processing. Kconfig:
`VIDEO_MEDIATEK_CAMSV_MT8173`, tristate, depends on `ARCH_MEDIATEK || COMPILE_TEST`, `VIDEO_DEV`,
`OF`, `PM` and `MTK_IOMMU || COMPILE_TEST`; selects `MEDIA_CONTROLLER`, `V4L2_ASYNC`,
`VIDEO_V4L2_SUBDEV_API`, `VIDEOBUF2_DMA_CONTIG`.

CAMSV was chosen over pass 1 of the ISP because it is small (about 20 registers: top, TG, one
write DMA, its own interrupt), needs no command queue or tuning, and has a public model: the
MT8365 CAMSV driver posted upstream in the ISP 3.0 series has the same register layout, offset
for offset, including the odd placement of the second unit's DMA inside the first unit's page.

### What the driver does

Per node (camsv0 at 0x15009000 with GIC_SPI 214, camsv1 at 0x15009800 with GIC_SPI 215):

- `reg` "camsv" is the top and the TG (the driver requires at least 0x450 bytes), `reg` "dma" is
  the IMGO_SV window (at least 0x20 bytes). Both are mapped with `devm_ioremap()` without
  requesting the region, because camsv1's "dma" (0x15009228) lies inside camsv0's "camsv"
  (0x15009000 + 0x800). `devm_platform_ioremap_resource()` would fail with -EBUSY on the second
  node.
- The instance index comes from the device tree: the port number of the remote seninf endpoint,
  port@5 (mux 3) is 0, port@6 (mux 4) is 1; anything else fails probe. It names the video node
  (`mtk-camsv0`, `mtk-camsv1`) and the subdev (`mtk-camsv0-sd`, `mtk-camsv1-sd`) and marks the
  unit in the reset guard described below.
- Probe refuses with -ENODEV unless `device_iommu_mapped()`. The larb2 port of the CAMSV DMA is
  unknown, the node claims every larb2 port, and the safety net is that every write is
  translated: without translation a write through an unknown port would reach physical memory.
  The DMA mask is 32 bits (BASE_ADDR is a 32-bit register).
- Clocks by name, in bulk: `cam_sv`, `cam_smi`, `sen_tg`, `sen_cam`, enabled in runtime resume.
- The IRQ is requested with `IRQF_NO_AUTOEN`. `enable_irq()` comes only after the unit is powered
  and configured, `disable_irq()` at stop, so the handler never touches registers of a gated
  block.
- Subdev: pad 0 sink (`MUST_CONNECT`), pad 1 source, active-state API. `set_fmt` on the sink
  propagates to the source; the source is read-only; the sink format cannot change while the
  entity streams (-EBUSY). Entity function `PROC_VIDEO_PIXEL_FORMATTER`. Link validation is the
  default format comparison. The subdev registers with `v4l2_async_register_subdev()`, its
  fwnode being the device's; seninf matches it by the remote endpoint.
- When seninf registers the subdev, the driver creates the video node on seninf's v4l2_device:
  `VIDEO_CAPTURE_MPLANE | STREAMING | IO_MC`, vb2 with dma-contig memory, MMAP and DMABUF, and an
  immutable enabled link from pad 1 to the node. Unregistering removes it with
  `vb2_video_unregister_device()`, which stops a running stream.
- Lifetime: the driver structure is reference counted (probe holds one reference, each
  registration of the subdev another), and a fresh video device with its own queue and lock is
  allocated for every registration and freed by its release callback. A node held open across the
  unbinding of the unit or of seninf therefore stays valid.

### Formats

The unit runs with PAK_SEL set, which bypasses the packer and writes one sample per 16-bit word.
The 10 bits land at [13:4] of the word (black level 64 reads 1024), so each word is a 14-bit
sample whose low 4 bits are zero. The video node therefore offers the 14-bit Bayer formats
(`V4L2_PIX_FMT_SGRBG14` and the three other orders) for the media bus codes
`MEDIA_BUS_FMT_S*10_1X10`. CAMSV does not process the samples, so the Bayer order, which a sensor
flip changes, only names the data.

Width and height are even, 80x60 to 8190x8190. The minimum is the MT8365 value; the maximum
follows from the register fields (STRIDE [13:0] holds at most 16380 bytes for 16-bit samples, the
end line of GRAB_LIN has 13 bits). `bytesperline` = width * 2, `sizeimage` = `bytesperline` *
height; the stride cannot be chosen by user space. An even width keeps the line a multiple of 4
bytes, which is also all that two-pixel mode needs.

The video node's format is compared with the subdev's source pad in `start_streaming`, for the
unit's own instance only, not in a `link_validate` of the video entity.

### Register programming at start

`start_streaming` starts the media pipeline, checks the format, asks the source how many pixels
per clock it will send (see "Two-pixel mode"), resumes the device and then writes, in stock order:

1. Reset, only when the other unit is not running (see below): SW_CTL = IMGO_RST_TRIG; poll
   IMGO_RST_ST for up to 1 ms (warn once on timeout and continue); SW_CTL = 0; = SW_RST; = 0.
   Stock writes 1, 0, 4, 0 and means to wait for IMGO_RST_ST, but its poll does nothing; the
   bounded poll is what the MT8365 driver does.
2. INT_EN = 0x000B04F1: stock's 0x481 (VS1, SOF1, PASS1_DON) plus the error causes 0x000B0070
   (TG_ERR, TG_GBERR, TG_DROP, IMGO_ERR, IMGO_OVERR, IMGO_DROP).
3. VF_CON &= ~SINGLE (bit 1)
4. MODULE_EN = 0x4000001D (DB_EN, IMGO_EN, PAK_SEL, PAK_EN, TG_EN): the unpacked variant
5. CLK_EN = 0x8005
6. PAK [2:0] = 2 (RAW10, one pixel) or 6 (RAW10 with DBL_MODE, two pixels)
7. FMT_SEL = (v & ~0x0F030007) | 0x01000001, or | 0x03000001 in two-pixel mode
8. TG_SEN_MODE: bit 1 (DBL_DATA_BUS) per pixel mode, then |= CMOS_EN, then |= bit 2: 0x5 or 0x7
9. GRAB_PXL = width << 16, GRAB_LIN = height << 16; pixels, in two-pixel mode too
10. PATH_CFG &= ~0x13
11. VF_CON: bit 1 = 0, |= 0x1000
12. XSIZE = width * 2 - 1, YSIZE = height - 1, STRIDE = `bytesperline` | 0x10000 (BUS_SIZE 1,
    BUS_SIZE_EN 0, in two-pixel mode too), CON = 0x80404080, CON2 = 0x00808000, CROP = 0
13. IMGO_FBC = FB_NUM 1 (0x00010000), then |= FBC_EN (0x4000); stock order
14. BASE_ADDR = first vb2 buffer, written directly while VF is off
15. `v4l2_subdev_enable_streams()` on the seninf mux pad: seninf and the sensor start
16. read INT_STATUS to clear it, `enable_irq`, VF_CON |= VFDATA_EN

For 2048x1536 this gives XSIZE 0xFFF, YSIZE 0x5FF, STRIDE 0x00011000, GRAB_PXL 0x08000000 and
GRAB_LIN 0x06000000. For 4208x3120 in two-pixel mode: PAK 0x6, FMT_SEL 0x03000001, TG_SEN_MODE
0x7, GRAB_PXL 0x10700000, GRAB_LIN 0x0C300000, XSIZE 0x20DF, YSIZE 0xC2F, STRIDE 0x000120E0,
with `bytesperline` 8416 and `sizeimage` 26257920.

Two values differ from what stock would write, and both differences were found on hardware.
Stock never runs CAMSV on this SoC, so its values for it were never tried:

- IMGO_FBC. With FB_NUM 0, the reset value, the DMA drops every frame, FBC_EN clear included:
  IMGO_DROP at once and not a byte written. The reading "FBC off, the DMA writes every frame"
  was wrong. The driver gives the DMA one buffer credit (FB_NUM 1, then FBC_EN) and returns it at
  every PASS1_DON by pulsing RCNT_INC (1, then 0; on CAMSV the bit does not clear itself).
- IMGO_SV_CON. Stock's 0x08404080 reads back as 0x00404080: bits [27:24] do not exist, and
  MAX_BURST_LEN is [31:28], as on the MT8365 and on pass-1 IMGO (0x801010B0). With a burst of 0
  the DMA issues no request at all: SMI_LARB_STAT of larb2 (0x15001000) stays 0, the TG overruns
  (TG_ERR; TG_FRM_CNT_ST, 0x444, [3:0] = 1) and, unpacked, IMGO_OVERR fires about every 54 us.
  The driver writes a burst of 8 and keeps stock's other fields: 0x80404080.

Reset guard: the DMA registers of the second unit sit in the page of the first, and whether one
unit's reset reaches the other's DMA is unknown. Stock resets the units only while none is
running, and the driver does the same: a unit is reset at start only if the other is idle, and at
stop only when it was the last one running.

### Buffer protocol

IMGO_SV_BASE_ADDR is double-buffered: the hardware latches it at SOF, so the address written while
frame N is captured is used for frame N + 1. State under the interrupt lock: `cur` (the buffer
the DMA writes during this frame, latched at the last SOF), `next` (the buffer in BASE_ADDR, to be
latched at the next SOF) and the `queued` list.

- Start: `next` = first queued buffer, written to BASE_ADDR before VF_EN.
  `min_queued_buffers` = 2.
- PASS1_DON: return the buffer credit (RCNT_INC pulse). If `cur` is NULL, count `spurious`. If
  `cur` == `next` (a held buffer), count `dropped`: the frame is overwritten next time. Otherwise
  `vb2_buffer_done(cur)`, DONE or, if an error bit came in during this frame, ERROR.
- SOF: if `cur` is still set (no PASS1_DON seen), count `lost_done` and complete it as ERROR
  unless it is also `next`. Then `cur` = `next`; stamp sequence and timestamp (taken at SOF,
  MONOTONIC, `TSTAMP_SRC_SOE`). Pop a queued buffer into `next` and write BASE_ADDR. With nothing
  queued `next` stays equal to `cur`: the buffer is held.
- `buf_queue` only appends to the list. Only the SOF handler retargets the DMA, because whether
  the hardware has latched the base address since the last SOF the driver saw cannot be told
  from outside the handler.
- A status with PASS1_DON and SOF together is handled in that order.

The DMA therefore only ever targets vb2 buffers that the driver owns, and no spare buffer is
needed. The buffer ring is not handed to the hardware as the MT8365 driver does (FB_NUM = number
of vb2 buffers, RCNT_INC at queue and after each done): that accounting is not explained
anywhere, and a mismatch could let the DMA write a buffer that user space owns.

### Stop

Also the error path of start; removal of the driver falls back to it.

1. `stopping` = true, wait up to 250 ms for one PASS1_DON (stock: "wait VD till DMA stop"), then
   VF_CON &= ~VFDATA_EN.
2. `v4l2_subdev_disable_streams()` on the seninf mux pad; seninf stops the sensor and powers the
   PHY down.
3. `streaming` = false; the handler stops touching state and BASE_ADDR.
4. Hardware stop: VF off, CMOS_EN off, FBC_EN off, MODULE_EN = 0, INT_EN = 0, reset (under the
   guard above), read INT_STATUS.
5. `disable_irq`, which waits for a running handler.
6. Print the counters if any error, lost or spurious count is non-zero or if no frame was
   delivered; return all buffers as ERROR; `pm_runtime_put`; `video_device_pipeline_stop`.

System suspend while streaming is refused with -EBUSY in `.prepare`, which runs for every device
before any is suspended; by `.suspend` time the sensors would already be powered down under a
running pipeline. There is no stop and restart path.

### Interrupts and errors

Counters: frames, dropped (held), lost_done, spurious, tg_err, tg_gberr, tg_drop, imgo_err,
imgo_overr, imgo_drop, plus the number of interrupts, the union of all status bits seen since
start and the last status. They are printed by `VIDIOC_LOG_STATUS`, at stream stop as described,
and in debugfs `<dev_name>/status` together with the main registers. Each error interrupt also
logs the raw status, rate limited. debugfs `<dev_name>/regs` dumps every word of the top, TG and
DMA windows except INT_STATUS (which clears on read and belongs to the handler); it was added to
find the DMA stall described above and is not meant for upstream.

Storm guard: the interrupt line is level triggered, and a status that did not clear would call
the handler again at once, for ever. Legitimate interrupts come a few per frame (VS1, SOF1,
PASS1_DON). After 16 interrupts less than 50 us apart the driver masks INT_EN, stops the TG,
disables the line and puts the queue in the error state.

### Pipelines

Pipeline start uses `video_device_pipeline_alloc_start()`, which joins a pipeline that already
exists where `media_pipeline_start` would fail. Starting a pipeline validates every enabled link
in it. With seninf reporting only the routed sink and source pair as dependent and leaving a mux
without a sink unrouted, each CAMSV unit gets its own pipeline and an unconfigured second branch
cannot make the first start fail.

The camsv subdev has no `enable_streams` of its own: `start_streaming` of the video node calls
`v4l2_subdev_enable_streams()` on the seninf mux pad directly.

To set up a capture: the sensor format, the same on the seninf CSI sink pad, the same (read-only)
on the mux source pad, the same on pad 0 of `mtk-camsv<n>-sd`, and width, height and the matching
14-bit Bayer format on the video node. While streaming the unit raises a few interrupts per
frame, and `v4l2-ctl --log-status` shows the frame count rising with the error counters at 0.

### Unknowns and choices without evidence

- BASE_ADDR latched at SOF: inferred from the stock kernel (its ISR writes the next address at
  SOF) and the MT8365 driver. If the register acted at once, frames would land one buffer early:
  wrong content, but never a write to a buffer owned by user space except in a race between
  vertical blanking and interrupt latency.
- Whether one unit's SW_RST reaches the other unit's DMA registers (they live in the first unit's
  page): unknown; the reset guard avoids the question. It would not be a memory hazard: an
  address reset to 0 faults in the IOMMU.
- IMGO_RST_ST: whether it rises while the trigger is held is unknown; hence the bounded poll with
  one warning.
- The larb2 port of IMGO_SV and IMGO_SV_D: unknown. In stock no list names it.
- Minimum clock set: unknown; all four named clocks are enabled. Whether the TG runs on mm_sel or
  on the seninf pixel clock is unknown too.
- CON2, IMGO_SV_CON [23:8], TG_SEN_MODE bit 2, VF_CON bit 12: stock values, copied.
- Whether INT_STATUS latches a cause that is not enabled is not known for certain; see the
  hardware status.
- Stop wait of 250 ms and reset poll of 1 ms: chosen.
- Packed output (MODULE_EN 0x40000015, MediaTek's RAW10 packing) is not offered: mainline has no
  fourcc for it.

### Hardware status

Confirmed on 2026-11-27: both units capture, each alone and both at once (rear 4208x3120 on the
first unit with the front sensor at 2592x1944 on the second), at 30 frames per second without
errors. Also confirmed:

- INT_STATUS clears on read; the level interrupt does not retrigger. The storm guard stays as a
  safety net.
- The error causes 0x000B0070 in INT_EN are harmless and make TG and IMGO errors visible; without
  them only VS1 and SOF1 showed.
- Unpacked samples sit at [13:4] of the 16-bit word.
- Claiming all 21 larb2 ports works (the larb's MMU_EN reads 0x1FFFFF). Which port the CAMSV DMA
  uses is still unknown.
- CAMSV +0x02C reads 0x20130422, a version or date stamp. The TG layout matches the pass-1 TG:
  0x424 MEMIN_CTL (0x1430 at reset), 0x444 FRM_CNT_ST ([3:0] overrun frame count), 0x448
  FRMSIZE_ST, 0x44C INTER_ST ([13:8] = 1 when idle).
- Packed output also works on the hardware (`bytesperline` 2560 at 2048 wide); its bit order was
  not checked.

Changed as a result of the test: the two values above (IMGO_FBC with one credit, IMGO_SV_CON
with a burst of 8), the 14-bit pixel formats in place of 10-bit ones, the error causes in INT_EN,
and the debugfs register dump.

Not tested, or not recorded as tested: the latch point of BASE_ADDR on its own, a reset of one
unit while the other runs (the guard prevents it), sizes other than the three sensor modes used,
system suspend.

## Two-pixel mode

Above a certain pixel rate a seninf mux hands its capture unit two pixels per clock, and the
capture unit has to be set up the same way. The rear sensor at 4208x3120 and 30 frames per second
needs it. This section gives the stock rule, how the two drivers agree on the mode, and the
questions about the CAMSV side that the hardware test settled.

### The stock rule

`HalSensor::pixelModeArrange` in `libcam.halsensor.so` decides per sensor (the code for the main,
sub and second main sensor is the same, each on its own variables):

- JPEG sensor (sensorType 4): two pixels;
- YUV sensor (sensorType 2): two pixels if one field of the sensor driver information is 1;
- RAW sensor (sensorType 1): two pixels if `twopixelOn` != 0, or if
  ((cropW * cropH) / 1000) * (frameRate / 10) > 300000;
- otherwise one pixel;
- the property `camera.ef.test` set to 1..3 forces the main sensor to one pixel.

The arithmetic is all 32-bit unsigned: the product width * height, the division by 1000
truncating, the frame rate (kept in tenths) divided by 10 truncating, the product of the two, and
a comparison that selects two-pixel mode only if the result is strictly greater than 300000.

| input | unit and source |
|---|---|
| cropWidth | pixels; `ConfigParam.crop.w`, the sensor output width of the scenario |
| cropHeight | lines; `ConfigParam.crop.h` |
| frameRate | 0.1 fps: `ConfigParam.framerate` * 10 (`HalSensor::configure`), or `SENSOR_FEATURE GET_DEFAULT_FRAME_RATE_BY_SCENARIO` if 0 |
| twopixelOn | `ConfigParam.twopixelOn` |
| sensorType (static sensor information) | 1 RAW, 2 YUV, 4 JPEG |
| pixelMode (dynamic sensor information) | the result; feeds `setSeninfNMuxCtrl`, `setTg1Cfg` and `setSV1Cfg` |

Units: (kilopixels per frame) x (whole frames per second) = kilopixels of active image per
second. Blanking is not counted. The threshold is 300 Mpixel/s.

Only the rate term matters for CAMSV. `twopixelOn` is set by `NormalPipe_FrmB::configPipe`
(`libcam.iopipe.so`) for pass-1 IMGO-type ports wider than 0x900 = 2304 pixels; that is the pass-1
twin-mode forcing and does not apply to a CAMSV driver. It is also why the front sensor at
2592x1944 runs two-pixel through stock's pass 1 and one-pixel here.

### The rule in the seninf driver

`mtk_seninf_rate_to_pixels_per_clock()` is the rule as it stands:
(width * height / 1000) * fps > 300000, with
fps = floor(`V4L2_CID_PIXEL_RATE` / ((width + HBLANK minimum) * (height + VBLANK minimum))).

- width and height: the seninf sink format of the routed CSI port. After link validation that is
  the sensor format, the mux source format and the CAMSV sink format.
- HBLANK and VBLANK: the minimum of each control, read with `v4l2_query_ext_ctrl()`. Together they
  give the highest frame rate the sensor mode can run at. Reasons: (a) the pixel mode is fixed
  for the stream while the blanking may change during it (VBLANK for exposure and frame-rate
  control; HBLANK is writable on some sensors, imx219 for one), so the decision must hold at the
  fastest rate the mode allows; (b) the decision does not depend on blanking values that user
  space sets between CAMSV's query and seninf's start; (c) stock passes the nominal rate of the
  scenario, and for both sensors here HBLANK is read-only (minimum = maximum = value) and the
  VBLANK minimum equals its default and the rate of the stock scenario, so the result equals
  stock's for every stock mode.
- PIXEL_RATE: the current value. The control is read-only by definition and follows the sensor
  mode and link frequency. Its range is no usable bound in general: ov5640.c registers [lowest
  rate, highest rate] and changes only the value per mode; ov5648.c, ov8865.c and imx214.c
  register [1, INT_MAX]. Using the maximum would put such sensors in two-pixel mode for every
  mode. A change of sensor mode or link frequency between CAMSV's query and seninf's start is
  caught by the agreement check below.
- A sensor without PIXEL_RATE: -EPIPE (raw sensors must have it). Missing HBLANK or VBLANK counts
  as 0, which over-estimates the rate, the safe direction.
- fps is truncated to an integer, as stock's frameRate / 10 is.

| sensor mode | PIXEL_RATE | hts x vts (min) | fps | kpix x fps | stock (cfg fps) | result |
|---|---|---|---|---|---|---|
| S5K3L8 4208x3120 30 fps | 566.4 M | 5808 x 3234 | 30 | 393840 | 393840 -> 2 | 2 pixels |
| S5K3L8 2048x1536 30 fps | 566.4 M | 5808 x 3206 | 30 | 94350 | 94350 -> 1 | 1 pixel |
| S5K3L8 4208x3120 15 fps (400 MHz table) | 400 M | 5808 x 4589 | 15 | 196920 | 196920 -> 1 | 1 pixel |
| S5K5E8 2592x1944 | 168 M | 2856 x 1968 | 29 | 146102 | 151140 -> 1 | 1 pixel |
| S5K5E8 1296x972 | 168 M | 5200 x 1062 | 30 | 37770 | 37770 -> 1 | 1 pixel |

An alternative was considered and not taken: a per-line rule (width * PIXEL_RATE / hts > limit).
It is physically closer to the FIFO constraint but is not what stock does. It gives the same
answers for all modes above (410, 200, 290, 152 and 42 Mpixel/s against 300).

### Mechanism: seninf decides, CAMSV asks with get_mbus_config

- seninf implements `.get_mbus_config` on its mux source pads and returns
  `type = V4L2_MBUS_PARALLEL`, `bus.parallel.bus_width` = pixels per clock * bits per pixel (10
  or 20 for RAW10). The link from a mux to CAMSV is an internal parallel bus with sync signals
  (the mux has VSYNC and HSYNC polarity bits); in two-pixel mode two samples travel side by side,
  so the bus is twice as wide ("DBL_DATA_BUS" in the TG). No new API, no exported symbols, no
  module parameters, no globals, no DT property.
- CAMSV calls it in `start_streaming`, after pipeline start and its own format check and before
  it configures the hardware, on the remote source pad. It accepts a parallel bus of once or
  twice the bits per pixel and treats -ENOIOCTLCMD as one pixel per clock (a generic source). Any
  other bus is -EPIPE.
- seninf's `enable_streams` computes the same value with the same function from the same inputs
  and programs PIX_SEL in SENINF_MUX_CTRL.
- Neither computation touches a register, and both run before `pm_runtime_resume_and_get`. The
  order of the register writes across seninf, CAMSV and the sensor does not depend on the mode.
- The agreement is enforced, not assumed. The two computations happen at different times (CAMSV
  `start_streaming`: pipeline start, `get_mbus_config`, CAMSV registers, seninf
  `enable_streams`), and the inputs could change in between:
  - seninf's own input, the sink format: `set_fmt` on an active sink format returns -EBUSY once
    the pad is part of a started pipeline (`media_pad_is_streaming()`, true from CAMSV's
    `video_device_pipeline_alloc_start()` on; `has_pad_interdep` makes only the routed CSI sink
    join the pipeline), not only once the port has users at the end of `enable_streams`. CAMSV's
    own `camsv_sd_set_fmt()` follows the same pattern (`media_entity_is_streaming()`).
  - everything else (the sensor's format, LINK_FREQ on sensors where it is writable): each mux
    keeps the value it reported (`mux->ppc`). `enable_streams` recomputes and fails with -EPIPE
    and "mux<n>: <a> pixel(s) per clock reported, <b> now" if they differ, before runtime PM or
    any register access. A report is consumed by that start: it is cleared when `enable_streams`
    fails, by `disable_streams`, and by a failing query; a new query on an idle mux overwrites
    it. While the mux is active, `get_mbus_config` returns the programmed value without
    recomputing. If no report exists (a capture unit that does not ask), `enable_streams` uses
    its own computation.
  - Mainline has a precedent for a receiver that keeps a negotiated pixels-per-clock value and
    applies it at stream start: cdns-csi2rx (`csi2rx->num_pixels[]`, set by
    `cdns_csi2rx_negotiate_ppc()`, used in `csi2rx_start()`).
- Why not "both derive it from the sensor's PIXEL_RATE": CAMSV would have to walk through
  seninf's internal routing (which CSI port feeds which mux) to find the sensor, a layering
  violation. seninf owns the sensor link and the mux, so it is the single decision point.
- Why not an exported helper (as `cdns_csi2rx_negotiate_ppc()` is for j721e-csi2rx): it needs a
  shared header outside these drivers and a hard module dependency. `get_mbus_config` keeps the
  two drivers independent and works through `v4l2_subdev_call()`.
- Link validation: the decision cannot be made in CAMSV's `.link_validate`.
  `v4l2_subdev_link_validate()` locks the active states of both the sink and the source for
  the pad operation, and seninf's `get_mbus_config` takes its own active state lock, which would
  deadlock on itself. Link validation therefore stays a format comparison
  (`v4l2_subdev_link_validate_default`), the pixel mode is negotiated at stream start after it,
  and everything two-pixel mode needs from the format (see below) is enforced by `set_fmt` and
  `try_fmt` on every pad, so any validated pipeline can run in two-pixel mode.

Lock order in `get_mbus_config`: seninf active state, then `seninf->lock`, then the sensor's
control handler lock; the same order that `link_setup` and `enable_streams` use. `mux->ppc` is
protected by `seninf->lock` like the rest of the mux state.

Debug messages (`dev_dbg`): seninf prints "mux3: CSI0, 2 pixel(s) per clock", CAMSV prints
"4208x3120, 2 pixel(s) per clock".

### Grab window units in two-pixel mode: pixels

Stock evidence, all of it for TG1 of pass 1:

1. `setSV1GrabRange` and `setTg1GrabRange` (`libcam.halsensor.so`) write their arguments
   unmodified (PXL_E [30:16], PXL_S [14:0], lines likewise). They take no pixel mode and shift
   nothing.
2. `HalSensor::seninfControl`: TG1 gets `setTg1GrabRange(u4PixelX0, u4PixelX1, Y0, Y1)` in both
   pixel modes, with pixel coordinates from `HalSensor::configure`
   (X0 = GrabStartX + ((SensorWidth - crop.w) >> 1), X1 = X0 + crop.w). SV1, in the
   virtual-channel branch, gets `setSV1GrabRange(0, VC1_SIZEH, 0, VC1_SIZEV)` together with
   `setSV1Cfg(.., pixelMode)` of the main sensor. Nothing is halved anywhere.
3. Nothing else writes the CAMSV grab registers: the literal 0x9418 occurs only in
   `setSV1GrabRange` (searched in `libcam.halsensor.so`, `libimageio.so`,
   `libimageio_plat_drv.so` and `libcamdrv.so`).
4. Stock runs TG1 two-pixel at 4208 wide (rear full-size capture, pixelMode 1, ISPMode 4, twin).
   `ISP_RAW_PIPE::_config` (twin branch, `libimageio_plat_drv.so`) copies the physical registers
   0x4418 and 0x441C to the command-queue copy unchanged, and the twin calculation
   `dual_cal_main` (`libcamdrv.so`, its input copied from 0x4418 by `dual_copy_reg_to_input`)
   takes PXL_E - PXL_S as the image width in pixels and splits it for the two raw pipes (DMX crop
   = half the width, made even upwards, plus overlap; the RRZ input width is checked against it).
   If the TG counted pairs, 4208 pixels would need PXL_E = 2104 and the twin split would be
   wrong. So for TG1 the grab window is in pixels in two-pixel mode, and stock exercises that
   configuration at run time.
5. CAMSV's TG has the identical register layout (the same TG IP; the public MT8365 driver has
   identical offsets), so pixel units were inferred for it.

The driver writes GRAB_PXL = (0, width) in both modes, 0x10700000 for 4208. The hardware test
confirmed it for the CAMSV TG.

### Bus size: stock does not tie the STRIDE bus size to the pixel mode

1. `setSV1Cfg`: pixelMode 1 sets TG_SEN_MODE bit 1 and FMT_SEL [27:24] = 3; otherwise bit 1 is
   cleared and [27:24] = 1.
2. `CamIOPipe::configPipe` (`libimageio.so`) builds the CAMSV FMT_SEL value with write mask
   0x0F030000: [27:24] = 3 if the SV1 two-pixel flag is set, else 1, for Bayer input; 0 for YUV,
   1 for JPEG. PAK bit 2 (DBL_MODE) is the same flag.
3. `PipeImp::configDmaPort` builds the IMGO_SV DMA configuration (the bus fields of STRIDE) from
   the image format only: Bayer formats (codes 0x10c..0x10f) give format_en 0, format 0,
   bus_size_en 0, bus_size 1. The pixel mode is not an argument (the call for camsv_imgo is
   `configDmaPort(port, cfg, pixel_byte, 0, 1, 0)`). So STRIDE = stride | 1 << 16 with
   BUS_SIZE_EN = 0 in both modes.

Stock thus programs FMT_SEL [27:24] = 3 for two-pixel mode and leaves STRIDE BUS_SIZE = 1 with
BUS_SIZE_EN clear. With the enable clear the STRIDE field is presumably ignored and the DMA
follows FMT_SEL. The driver does exactly that. (The MT8365 driver sets BUS_SIZE_32 in STRIDE and
does not touch FMT_SEL [27:24].)

### Stock's own CAMSV pipe never configures a two-pixel CAMSV top for IMGO_SV

In `CamIOPipe::configPipe` the SV1 two-pixel flag is set from the pixel mode of the input port
and then cleared unconditionally when the IMGO_SV output port (0x1200) is configured, in the
packed and in the unpacked branch. The SV2 path (port 0x1300) clears its flag the same way. Only a
JPEG input forces it back on (log string "sv1 jpg fmt must be in 2pix mode"). The CAMSV path of
`libimageio.so` would therefore write FMT_SEL bus 1 and PAK DBL 0 for Bayer even behind a
two-pixel mux. Combined with the virtual-channel branch of `libcam.halsensor.so` (mux PIX_SEL and
TG DBL_DATA_BUS from the main sensor's pixelMode) the final stock state would be "mux 2, TG DBL 1,
FMT_SEL bus 1, PAK DBL 0". Stock never streams CAMSV on this tablet (log string "camsv enque flow
r not supported yet" in `libcam.iopipe.so`), so that combination was never exercised either.

The driver programs two-pixel mode consistently everywhere (mux PIX_SEL, TG DBL_DATA_BUS, FMT_SEL
bus 3, PAK DBL_MODE), like the MT8365 driver, which always runs CAMSV two-pixel with TG DBL and
PAK DBL.

### Width and alignment in two-pixel mode

Stock (`_queryXsize_imgo` and `_query_pix_mode_constraint` in `libcam.iopipe.so`, called from
`ISP_QuerySize`) requires the IMGO line length in bytes to be even and to satisfy
(bytes & mask) == 0, with the mask from a table {3, 1, 3} indexed by pixel mode (unknown, one
pixel, two pixels): one-pixel lines must be multiples of 2 bytes, two-pixel lines of 4 bytes. The
width is reduced by 2 until it fits.

For the driver's unpacked 16-bit layout (2 bytes per pixel) that is exactly "even width", and the
TG needs pixel pairs, also "even width". It is applied on every pad:

- sensors: fixed modes, all even (4208, 2048, 2592, 1296);
- seninf: `set_fmt` reduces sink widths to even values (minimum 2, maximum 32766);
  `enum_frame_size` reports a minimum of 2. Heights are not constrained by this;
- CAMSV: the subdev's `set_fmt` and the video node's `try_fmt` reduce width and height to even
  values; frame sizes are enumerated with step 2.

No further 4-pixel alignment is needed for 16-bit unpacked output. Packed RAW10 output, which the
driver does not offer, would need width * 10 / 8 to be a multiple of 4 in two-pixel mode.

### Hardware status

Confirmed on 2026-11-27: 4208x3120 at 30 frames per second in two-pixel mode works with the grab
window in pixels (GRAB_PXL 0x10700000), FMT_SEL 0x03000001, PAK 0x6, SENINF3_MUX_CTRL 0x9EFF8100
and STRIDE BUS_SIZE 1 with BUS_SIZE_EN 0. The pixel pairs come out in order. Throughput: unpacked
frames of 26.3 MB at 30 frames per second (790 MB/s) together with the front sensor at 2592x1944
and 30 frames per second on the second unit, without error. The modes that the rule puts in
one-pixel mode (S5K3L8 2048x1536, S5K5E8 2592x1944) capture as well.

Since the stock combination works, the alternatives that had been kept ready were not needed: a
grab end of width / 2, STRIDE BUS_SIZE 3 with BUS_SIZE_EN, and FMT_SEL bus 1 with PAK DBL 0 behind
a two-pixel mux.

Still open:

- Whether the STRIDE BUS_SIZE field matters at all when BUS_SIZE_EN is clear is still an
  inference; the test shows only that the stock combination works.
- Which clock the CAMSV TG runs on.
- 4208x3120 with the 15 fps (400 MHz) table runs one-pixel by the stock rule. Its line rate is
  290 Mpixel/s. It has not been run; the board's device tree lists 562 MHz only, so the table is
  not reachable there. If it showed overruns, that would bound the one-pixel throughput of the
  CAMSV TG.
- S5K5E8 1296x972 is not among the modes recorded as tested.

## S5K3L8 (rear sensor)

`s5k3l8.c` is a V4L2 sensor driver for the Samsung S5K3L8, a 13 Mpixel raw sensor, modelled on
mainline's `s5k3m5.c`. Its register tables are the stock values of MediaTek's GPL sensor driver.
Kconfig: `VIDEO_S5K3L8`, tristate, selects `V4L2_CCI_I2C`; the module is `s5k3l8`.

### Where every value comes from

"Vendor driver" is
`drivers/misc/mediatek/imgsensor/src/mt8173/s5k3l8_mipi_raw/s5k3l8mipiraw_Sensor.c` in the vendor
tree, `mt_cam.c` is `drivers/misc/mediatek/imgsensor/src/mt8173/camera_hw/mt_cam.c`; the numbers
after a colon are line numbers there.

| item | value | source |
|---|---|---|
| chip ID | 0x0000 (16-bit read) = 0x30C8 | vendor driver :1402-1405 reads 0x0000 and 0x0001 as bytes, the same thing |
| I2C | 7-bit 0x2d, 16-bit address, 16-bit data (`CCI_REG16`) | register reference |
| MCLK | 24 MHz, checked with `clk_get_rate` at probe | vendor driver :278 |
| lanes | 4, checked against the endpoint | vendor driver :279, table 0x0114 = 0x0300 |
| link frequency | 562 MHz (30 fps tables, 1124 Mbps per lane), 400 MHz (15 fps table, 800 Mbps) | register reference |
| pixel rate | 566.4 MHz (PLL multiplier 0xB1), 400 MHz (multiplier 0x7D) | 24 / 6 * multiplier / 5 * 4; the formula is inferred and matches the two pclk values of the vendor driver |
| HTS | 5808 (0x16B0) in all modes | tables (continuous-clock branch) |
| VTS | 3234 full size at 30 fps, 3206 at 2048x1536, 4589 full size at 15 fps | tables, 0x0340 |
| exposure | 0x0202, minimum 4, margin 5, default 0x0200 | vendor `set_shutter` :428-463; the tables write 0x0202 = 0x0200 |
| gain | 0x0204 = 32 * gain, 0x20..0x200 (1x..16x), step 1 | vendor `set_gain` :488-511 (register = gain / 2, gain base 64) |
| flips | 0x0101 bit 0 H, bit 1 V; Bayer GRBG / RGGB / BGGR / GBRG for none / H / V / HV | comments at vendor driver :551-586 |
| stream | 16-bit write 0x0100 = 0x0100 (plus the flip bits in the low byte), 0 for off | register reference; the same scheme as s5k3m5 |
| test pattern | on: 0x6028 = 0x2000, 0x602A = 0x1082, 0x6F12 = 0x0000, 0x3734 = 0x0001, 0x0600 = 0x0308; off: 0x6F12 = 0x8010, 0x3734 = 0x0010, 0x0600 = 0x0300 | vendor driver :2216-2237 |
| continuous clock | 0xB0A0 = 0x7D (8-bit write) | vendor driver :1046-1051 (the #else branch; NONCONTINUEMODE is not defined) |
| power-on list | reset low 1 ms, vdda 1 ms, vddio 1 ms, vddd 10 ms, afvdd 10 ms, reset high 5 ms, MCLK 1 ms, then 10 ms before the first access | mt_cam.c:39-49 |
| power off | the stock list backwards, each step followed by the delay of the entry before it | mt_cam.c:239-256 |

The tables were generated mechanically from the vendor driver (a script parsed the
`write_cmos_sensor` and `write_cmos_sensor_byte` calls and took the #else side of NONCONTINUEMODE)
and compared entry by entry with a separate transcription of the same tables: init (412 writes; a
count of 413 includes both 0xB0A0 variants) and the 2048x1536 table match exactly. Mode tables:

- 4208x3120 at 30 fps = `capture_setting`, branch currefps == 300 (vendor driver :1105-1149)
- 2048x1536 at 30 fps = `preview_setting` (vendor driver :1057-1099)
- 4208x3120 at 15 fps = `capture_setting`, branch currefps == 150 (vendor driver :1197-1241); the
  default branch is identical except that it writes 0x0100 as single bytes.

Each mode table keeps its leading 0x0100 = 0 and drops its closing 0x0100 = 0x0100; the stream-on
is written after the controls. The init table is split into two arrays for readability only:
`s5k3l8_fw_patch_regs` is the first 155 writes, up to the last 0x6F12 of the patch at
0x2000:2450, and `s5k3l8_init_regs` is the remainder, ending with 0xB0A0 = 0x7D and 0x0100 = 0.

Size of the smaller mode: the vendor comment says 2104x1560, the output-size registers say
2048x1536. The driver uses 2048x1536, and that is the size captured on hardware.

### Design choices

- Init (firmware patch and analogue table) is written once per power-up, as stock does at open.
  It is written in `pre_streamon`, which seninf calls before it sets up and calibrates the
  receiver, or at stream-on if nobody called that. A flag is cleared in the runtime-resume and
  runtime-suspend callbacks. Controls are not written to the sensor before the init table has
  been; `__v4l2_ctrl_handler_setup` applies them at stream-on.
- Power order. By default MCLK is enabled before reset is released, the mainline convention.
  Stock releases reset before it enables the MCLK output (bit 29), after PCEN and the divider
  are set. Which order the sensor needs was unknown, so probe tries both: if the chip-ID read
  fails with a bus error (not a mismatch), it powers off, switches to the stock order for the
  lifetime of the device and retries once; success in that order is logged ("sensor answers with
  reset released before MCLK"). A mismatching ID fails probe with -ENODEV after powering off. In
  the stock order the clock is prepared before the rails and enabled after reset release, which
  maps onto the seninf clock provider (prepare = PCEN and divider, enable = bit 29).
- The supplies vdda, vddio, vddd and afvdd are enabled one by one in stock order with the stock
  delays, not with `regulator_bulk_enable`, which does not guarantee an order. afvdd (VGP3) is
  the autofocus actuator rail of the same module and is in the stock list for that reason; the
  driver switches it with the sensor.
- VGP1 (vddd here) carries the stock DTS comment "only for i2c#3". The driver turns it off at
  runtime suspend. If the EEPROM at 0x50 or the lens actuator need it while the sensor is off,
  the board device tree must give them the same supply or mark VGP1 always-on.
- The link frequency control is read-only and follows the mode. Modes are filtered by the
  endpoint's `link-frequencies`: <562000000> gives 4208x3120 at 30 fps and 2048x1536 at 30 fps;
  <400000000> gives only 4208x3120 at 15 fps; with both, the 15 fps table is shadowed by the 30
  fps one of the same size (the first listed wins), so it is reachable only if the board lists
  400 MHz alone. 15 fps at 562 MHz is available anyway through VBLANK.
- Default mode: 4208x3120 at 30 fps, the first entry.
- PIXEL_RATE is the video-timing rate (566.4 or 400 MHz), so
  (width + hblank) * (height + vblank) / pixel_rate gives the real frame time (30.15, 30.42 and
  15.01 fps). It is not link_freq * 2 * lanes / 10, which would be 449.6 MHz. A receiver that
  sizes anything from PIXEL_RATE sees the larger, video-timing number.
- HFLIP and VFLIP are grabbed while streaming, because they change the Bayer order. `set_fmt`
  returns -EBUSY when it would change the mode of a streaming sensor.
- Test pattern menu: "Disabled" and "Vendor test pattern" (0x0308). The off sequence is written
  only on a transition from on to off while powered; the init table already leaves the pattern
  off (it writes 0x2000:1082 = 0x8010 and 0x3734 = 0x0010; 0x0600 is left at its reset value).
- Selection: CROP, CROP_DEFAULT and CROP_BOUNDS are (8, 8, 4208, 3120) for every mode; all tables
  use x 8..4215, y 8..3127. NATIVE_SIZE 4216x3128 is a guess (the largest end address used, plus
  1); the real size of the pixel array is unknown.
- System sleep: `DEFINE_RUNTIME_DEV_PM_OPS` (forced suspend and resume). A stream running across
  system suspend is not restarted by the sensor driver.
- The register defines are at the top of `s5k3l8.c`, as in every sensor driver under
  `drivers/media/i2c` and in `s5k3m5.c`.
- Control values to expect: link_frequency 562000000, pixel_rate 566400000, vertical_blanking 114
  (4208x3120) or 1670 (2048x1536), horizontal_blanking 1600 or 3760. Register 0x0005 (8-bit) is
  the frame counter (SMIA frame_count) and can serve as a check that the sensor streams, whatever
  the receiver does.

### Fixed relative to the s5k3m5 model

- s5k3m5's `get_selection` returns height = width; not copied.
- s5k3m5 does not check `ctrl_hdlr->error` before it dereferences vflip and hflip; this driver
  checks the pointers.
- s5k3m5 writes the VBLANK control in its mode change with the old mode's height (the mode
  pointer is updated last); here the mode pointer is updated first.

### A stock quirk

The vendor `set_mirror_flip` writes 0x0101 with a 16-bit write (0x0101 = 0x00, 0x0102 = value),
so the stock driver can never have flipped the image; the stock HAL only calls it with
IMAGE_NORMAL anyway. This driver puts the flip bits in the low byte of the 16-bit write to 0x0100
(0x0100 = 1, 0x0101 = flips), as s5k3m5 does.

### Hardware status

Confirmed on 2026-11-27: the sensor answers with the default power order (MCLK before reset
release), so the fallback to the stock order did not come into play. It streams at 2048x1536 and
at 4208x3120, both at 30 frames per second, over 4 lanes at 562 MHz. The vendor test pattern
(0x0308) is colour bars; they come out right, with Bayer order GRBG, black level 64 and the full
10-bit range.

Not tested: flips on this part (the Bayer order table for them comes from the vendor comments),
the 15 fps table at 400 MHz, the stock power order, the guess for NATIVE_SIZE.

## S5K5E8 (front sensor)

`s5k5e8.c` is a V4L2 sensor driver for the Samsung S5K5E8, a 5 Mpixel raw sensor with 8-bit
registers on a 16-bit address, also modelled on `s5k3m5.c` and with the register tables of
MediaTek's GPL driver. Kconfig: `VIDEO_S5K5E8`, tristate, selects `V4L2_CCI_I2C`; the module is
`s5k5e8`.

### Where each value comes from

"Vendor driver" is
`drivers/misc/mediatek/imgsensor/src/mt8173/s5k5e8yx_mipi_raw/s5k5e8yxmipiraw_Sensor.c` in the
vendor tree; `mt_cam.c` is in `camera_hw/` beside it, `kd_sensorlist.c` one directory up, and
`kd_imgsensor.h` in `drivers/misc/mediatek/imgsensor/inc/`.

| item | value | source |
|---|---|---|
| I2C | 7-bit 0x10, 16-bit address, 8-bit data | register reference; vendor driver :154, :194-198 |
| 0x0107 | never written | stock `open()` writes 0x5A there (vendor driver :1058-1062), which moves the sensor to 0x2d, the address of the rear sensor |
| chip ID | 0x0000 high, 0x0001 low, two byte reads, = 0x5E80 | vendor driver :218-222; kd_imgsensor.h:197 |
| lanes | 2 (0x0114 = 0x01) | vendor driver :153, :513 |
| link frequency | 418 MHz (836 Mbps per lane, 0x0820/1 = 0x0344) | register reference |
| pixel rate | 168 MHz (stock `.pclk` for both modes; fps = pclk / (LLP * FLL)) | vendor driver :53, :66 |
| 2592x1944 | stock `capture_setting`, default (30 fps) branch :725-795; LLP 2856, FLL 1968 | vendor driver |
| 1296x972 | stock `preview_setting` :485-577; LLP 5200, FLL 1062, 2x2 binning | vendor driver |
| init | stock `sensor_init` :437-482 (37 writes) | vendor driver |
| stream on | 0x3C16 = 0, 0x3C0D = 4, 0x0100 = 1, 1 ms, [0x3C22 = 0, 1296x972 only], 0x3C0D = 0 | vendor driver :570-575, :789-792 |
| stream off | 0x0100 = 0, then one frame (stock "Delay 1 frame", 33..83 ms, at the start of each mode function) | vendor driver :491-492 |
| exposure | 0x0202/0x0203, minimum 2, margin 6 | vendor driver :131-132, :282-283 |
| gain | 0x0204/0x0205 = 32 * gain (1x = 0x20) | vendor driver :349-357 |
| FLL / LLP | 0x0340/1, 0x0342/3 | vendor driver :211-214 |
| flip | 0x0101 bit 0 H, bit 1 V | vendor driver :402-435 |
| test pattern | 0x0601: 0 off, 1 solid, 2 bars, 3 fade; 0x3200 = 0 in both cases | vendor driver :1587-1603 |
| power on | PDN low 1 ms, RST low 1 ms, AVDD 1 ms, DOVDD 1 ms, DVDD 1 ms, PDN high 1 ms, RST high 1 ms, MCLK 1 ms, then 10 ms | mt_cam.c:52-61, kd_sensorlist.c:1545 |
| power off | the reverse, 1 ms per step, MCLK first | mt_cam.c:239-256 |
| MCLK | 24 MHz from seninf MCLK2 (clock index 1) | register reference; board device tree |
| first pixel | Gr: `MEDIA_BUS_FMT_SGRBG10_1X10` | vendor driver :151 |

### Design choices

- All 16-bit quantities (exposure, gain, FLL) are written as two 8-bit writes, MSB register
  first, exactly as stock does; no auto-incrementing 16-bit write and no group hold (stock has
  the 0x0104 group hold commented out). At stream start every control is written before
  0x0100 = 1, so the write order between FLL and exposure only matters for changes while
  streaming (stock writes FLL first; here each control is written when it changes).
- The mode tables are split into a common PLL and lane block, a per-mode block for window,
  binning and timing, and a common 0x33xx tail. Concatenated they equal the stock tables write
  for write, minus the leading 0x0100 = 0 with its delay and the trailing stream-on sequence,
  both of which the driver issues itself: standby and 33 ms before the PLL block, the stream-on
  sequence of the table above after the controls.
- `sensor_init` is written once per power-up, as stock does at open: in `pre_streamon`, which
  seninf calls before it sets up and calibrates the receiver, or at stream-on if nobody called
  that. The table starts with 0x0100 = 0. The sensor stays powered for 1 s after use
  (autosuspend).
- Stream off writes 0x0100 = 0 and waits one frame, computed from the current line and frame
  length.
- MCLK: `clk_prepare()` before the rails and `clk_enable()` as the last power-up step. With the
  seninf clock provider (prepare = PCEN and divider, enable = PH_CNT bit 29) this mirrors stock
  exactly: stock user space programs PCEN and the divider before the kernel power list runs, and
  the kernel sets bit 29 last, after RST is released. Whether the sensor requires this order is
  unknown; the stock order was chosen.
- The regulators are enabled one by one in stock order (vdda, vddio, vddd) with 1 ms gaps, not
  with `regulator_bulk_enable`, which does not guarantee an order. The driver does not set
  voltages; the board device tree pins VCAMA to 2.8 V, VGP2 to 1.8 V and VGP1 to 1.22 V.
- VGP1 ("only for i2c#3" in the stock DTS) is vddd here and is switched off when the sensor
  suspends. The rear sensor shares it. If i2c3 needs it for its pull-ups, the board must keep it
  always-on; the driver cannot know.
- `reset-gpios` and `powerdown-gpios` are optional in the driver and both `GPIO_ACTIVE_LOW` in
  the device tree (MT6397 GPIO15 and GPIO20). They are requested asserted (`GPIOD_OUT_HIGH`) at
  probe.
- Flips change the Bayer code (index (v << 1) | h over GRBG, RGGB, BGGR, GBRG; inferred from
  geometry) and are grabbed while streaming. seninf and CAMSV accept all four orders.
- Selection: CROP and CROP_DEFAULT are (8, 8, 2592x1944), the stock readout window of both modes.
  CROP_BOUNDS and NATIVE_SIZE are 2608x1960, from the sensor's CCS limit registers (x_addr_max
  2607 at 0x1184, y_addr_max 1959 at 0x1186).
- `set_fmt` returns -EBUSY when it would change the mode of a streaming sensor. The mode pointer
  is updated before the control ranges, so the VBLANK handler sees the new height (s5k3m5 updates
  it after, which makes its VBLANK handler use the old height).
- Colourspace RAW. s5k3m5 reports SRGB, and so does the S5K3L8 driver.

### Unknown, or chosen without evidence

- Upper limit of the analogue gain: stock clamps nothing; 0x200 (16x) was chosen to match the
  rear sensor. The control is in register units (0x20..0x200, steps of 1/32), not in integer
  multiples.
- 0x3C0D, 0x3C22, 0x3200 and all of `sensor_init` and the 0x33xx tail have no known meaning;
  stock values. 0x3C16 is named PLL2_PD from the vendor comment only. The PLL values are stock;
  their arithmetic is not known, so the tables can be replayed but no new mode can be computed.
- Whether a 2-byte auto-incrementing write would work (not used).
- The pixel rate of 168 MHz is the value of the stock table; 418 MHz * 2 * 2 / 10 = 167.2 MHz
  would be the CSI-2 payload rate. Frame rates computed with 168 MHz match the stock fps.
- Delay after stream-on before 0x3C0D = 0: stock's 1 ms.
- Settle time after MCLK enable: 1 ms (power list) plus 10 ms (`kd_sensorlist.c`, "wait for power
  stable") = 11 ms.
- Default exposure 990 lines (0x03DE, the value in both stock tables); default gain 1x (the stock
  tables do not write 0x0204).

### Not done

- The 15 and 24 fps capture variants (other PLL tables; 15 fps needs a link frequency of 200
  MHz), the hs (640x480) and slim (1280x720) modes.
- OTP (AWB and AF data via 0x0A00.., `s5k5e8otp.c` beside the vendor driver). The stock OTP code
  uses address 0x20 (8-bit), which is 0x10 in 7 bits, so it would work at the default address.
- The frame counter at 0x0005 is likely the SMIA frame_count; stock does not use it.

### Hardware status

Confirmed on 2026-11-27: the sensor answers at 0x10 with the driver's power sequence and streams
at 2592x1944 and 30 frames per second over 2 lanes at 418 MHz, alone and together with the rear
sensor. Its colour bars (test pattern menu entry 2) come out right: Bayer order GRBG, black level
64, full 10-bit range.

Not tested, or not recorded as tested: 1296x972, flips (the Bayer order under flip stays
inferred), the solid and fade test patterns.

## Device tree

The SoC nodes are in `mt8173.dtsi`, all with `status = "disabled"`; the board file
`mt8176-xiaomi-cappu.dts` enables them and adds the sensors.

### SoC nodes

| label | node | contents |
|---|---|---|
| `csi0_phy`, `csi1_phy`, `csi2_phy` | `phy@10217000`, `phy@10218000`, `phy@10219000` | `mediatek,mt8173-mipi-csi-rx-phy`, reg 0x1000, `num-lanes` 4 / 4 / 2, `#phy-cells = <0>`; no clocks and no power domain (none is known) |
| `seninf` | `seninf@15008000` | `mediatek,mt8173-seninf`, reg 0x1000; clocks `cam_smi`, `cam_cam`, `sen_tg`, `sen_cam` (imgsys 2, 3, 4, 5) and `camtg` (`CLK_TOP_CAMTG_SEL`, 90); assigned parent `CLK_TOP_UNIVPLL_D26` (75); ISP power domain; `phys` csi0..2 with `phy-names` "csi0", "csi1", "csi2"; `#clock-cells = <1>`; ports port@0..6 |
| `camsv0` | `camsv@15009000` | `mediatek,mt8173-camsv`; reg <0x15009000 0x800> "camsv", <0x15009208 0x20> "dma"; GIC_SPI 214, level low |
| `camsv1` | `camsv@15009800` | reg <0x15009800 0x800> "camsv", <0x15009228 0x20> "dma"; GIC_SPI 215, level low |

Both camsv nodes have the clocks `cam_sv`, `cam_smi`, `sen_tg`, `sen_cam` (imgsys 6, 2, 4, 5), the
ISP power domain, `mediatek,larb = <&larb2>`, `iommus` with all 21 larb2 ports from
`M4U_PORT_IMGO` to `M4U_PORT_WR` (LCSO included), and `ports { port@0 }`.

What these rest on in the tree: `imgsys` (clock-controller@15000000) and `larb2` (larb@15001000,
ISP domain, listed in the IOMMU's `mediatek,larbs`) exist. Clock IDs are from
`include/dt-bindings/clock/mt8173-clk.h` (`CLK_IMG_CAM_SMI` 2, `CAM_CAM` 3, `SEN_TG` 4, `SEN_CAM`
5, `CAM_SV` 6, `CLK_TOP_CAMTG_SEL` 90, `CLK_TOP_UNIVPLL_D26` 75), the ports from
`mt8173-larb-port.h`, and `MT8173_POWER_DOMAIN_ISP` is 2. No other mt8173 node uses
`mediatek,larb`, and the camsv driver does not read it. No label clashes with the other mt8173
boards.

OF graph:

- The links inside the SoC are in the SoC file, because they are fixed in the silicon: seninf
  port@5 (`seninf_mux3_out`) with camsv0 port@0 (`camsv0_in`), seninf port@6 (`seninf_mux4_out`)
  with camsv1 port@0 (`camsv1_in`).
- port@0..2 (`seninf_csi0..2`) and port@3 and port@4 (`seninf_mux1`, `seninf_mux2`, which feed
  TG1 and TG2 of pass 1) are empty in the SoC file. A board adds its sensor endpoints under
  `&seninf_csi0` and `&seninf_csi1`.

dtc 1.7.2 warns about `graph_child_address` for the two camsv `ports` nodes with a single
`port@0`. The existing hdmi node has the same pattern, and the kernel's own `scripts/dtc` has no
such check, so a kernel build prints nothing for it. No run of `dt_binding_check` or
`dtbs_check` against the bindings is recorded.

### Board

- `&i2c3` is enabled at 400 kHz, as on stock. Its pinctrl (`i2c3_pins_a`, pins 106 and 107) comes
  from the SoC file.
- `camera@10`, S5K5E8: `<&seninf 1>` (MCLK2) at 24 MHz; `reset-gpios = <&pio6397 15
  GPIO_ACTIVE_LOW>`, `powerdown-gpios = <&pio6397 20 GPIO_ACTIVE_LOW>`; vdda VCAMA, vddio VGP2,
  vddd VGP1; `orientation = <0>` (front), `rotation = <90>`; endpoint with data-lanes <1 2> and
  link-frequencies 418000000, to `seninf_csi1_in`.
- `camera@2d`, S5K3L8: `<&seninf 0>` (MCLK1) at 24 MHz; `reset-gpios = <&pio 15
  GPIO_ACTIVE_LOW>`; vdda VCAMA, vddio VGP2, vddd VGP1, afvdd VGP3; `orientation = <1>` (rear),
  `rotation = <270>`; endpoint with data-lanes <1 2 3 4> and link-frequencies 562000000, to
  `seninf_csi0_in`.
- The rotations follow stock's `getSensorOrientation`: Android SENSOR_ORIENTATION 90 for the rear
  sensor and 270 for the front one.
- seninf endpoints: `seninf_csi0_in` with data-lanes <1 2 3 4>, `seninf_csi1_in` with data-lanes
  <1 2>.
- Enabled: the three PHYs, seninf, camsv0, camsv1. CSI2 is unused; its PHY node is enabled all
  the same.
- Pins: `rear_camera_pins` is pin 41 as CMMCLK at 8 mA plus pin 15 as GPIO, output low (stock
  `camera_1_rst_cfgs`); `front_camera_pins` is pin 39 as CM2MCLK at 8 mA (see below).
- Regulators are pinned (minimum = maximum): VCAMA 2.8 V (the range was 1.5 to 2.8), VGP1 1.22 V
  (was 1.22 to 3.3), VGP2 1.8 V (was 1.0 to 3.3), VGP3 2.8 V (was 1.2 to 3.3). All of these
  voltages are in the MT6397 tables. With minimum = maximum the regulator core programs the
  voltage at registration; the rails are not switched on. The sensor drivers only switch them.
  Stock asks for 1.2 V on VGP1 and gets the LDO's lowest step, 1.22 V. VGP2 is the I/O rail on
  "p2" boards such as this one, and the PMIC comes up with 2.8 V selected on it.
- SDA3 and SCL3 read low while the four camera rails are off (as on stock), so the pull-ups of
  the bus most likely hang off one of them.

MT6397 GPIOs: the board already uses `<&pio6397 N flags>` (touch reset 12, panel reset 14, DA9212
enable 24), with `#gpio-cells = <2>`. Pins 15 (GPIO15/COL3) and 20 (GPIO20/ROW0) have GPIO as
function 0 in `pinctrl-mtk-mt6397.h`, and `mtk_pmx_gpio_request_enable()` switches a requested pin
to its GPIO mode, so they need no pinctrl state. The same holds for SoC GPIO15; its state is there
to hold reset low from the moment the pinctrl state applies, as stock does.

### What the camera nodes share with the remainder of the board

- i2c3 was disabled in the SoC file and unused by the board. SoC GPIO15, pins 39 and 41 and
  MT6397 GPIO15 and GPIO20 were unused as well (the Chromebooks use SoC GPIO15 as the DA9212
  interrupt; this board wires none).
- VCAMA, VGP1, VGP2 and VGP3 have no other consumer in the board file. On stock the only other
  consumer is the RT5659's `reg-1v8-supply` = VGP2, used only on p1 boards (`hardware_id == 0`,
  `sound/soc/codecs/rt5659.c:5214-5225` in the vendor tree). This unit is p2, and the mainline
  codec node uses the fixed regulator `codec_1v8`. Pinning the four rails therefore changes no
  constraint that something else depends on.
- I2C bus numbers move. The board has no i2c aliases, so buses are numbered in probe order. With
  i2c@11010000 enabled it becomes i2c-3, and i2c@11011000 and i2c@11013000 move from 3 and 4 to 4
  and 5. `cappu-helper` finds its bus by OF node and is unaffected; anything with a hard-coded
  `/dev/i2c-N` or `N-00xx` path is not.
- The module's EEPROM at 0x50 (at24) and the lens actuator are not described.

### Pin drive and supply names

- Pin 39 is driven at 8 mA, not 6 mA. Pins 39 and 41 are `MTK_PIN_DRV_GRP(.., DRV_BASE+0x20, ..,
  0)` in `pinctrl-mt8173.c`, and group 0 has the steps 4, 8, 12 and 16 mA.
  `mtk_pconf_set_driving()` returns -EINVAL for 6 mA (6 % 4 != 0); the pinctrl state would fail
  to apply, and with it the sensor probe. 8 mA is the nearest step not below what stock asks for.
  Stock writes its 6 mA to 0x100020F0, a block whose identity on the MT8173 is unknown, so the
  real pad drive on stock is unknown anyway.
- `afvdd-supply` on the S5K3L8 node carries VGP3. The supply names follow the s5k3m5 binding
  (vdda, vddd, vddio, afvdd).

### What the drivers have to observe

- The camsv register windows overlap by necessity. camsv0's "camsv" window, 0x15009000 to
  0x150097ff, contains both "dma" windows (0x15009208 and 0x15009228).
  `devm_platform_ioremap_resource*()` requests the region, so a second request fails with -EBUSY
  (camsv0's own "dma", and camsv1's "dma" inside camsv0's request). The driver maps with
  `devm_ioremap()` on the resource, without a request. The two "camsv" windows do not overlap
  each other. camsv0 must not touch offsets 0x200 to 0x247 through its "camsv" base. DMA offsets
  relative to the "dma" base: BASE +0x0, OFST +0x4, XSIZE +0x8, YSIZE +0xc, STRIDE +0x10, CON
  +0x14, CON2 +0x18, CROP +0x1c.
- The "camsv" window of 0x800 is the top (0x000 to 0x03c) plus the TG (0x410 to 0x44c). TG
  offsets stay as in the register reference (0x410 and up) relative to the "camsv" base.
- The CSI2 block has a clock lane and only two data lanes; its PHY node says so with
  `num-lanes = <2>`, and the PHY driver then leaves A+0x0C and A+0x10 alone.
- Empty ports (seninf port@2..4) carry no endpoint; the notifier iterates endpoints, not ports.
- Two devices claim the same 21 larb2 ports. mtk_iommu accepts that (one larb per device is its
  only rule), and on the MT8173 all IOMMU masters share one group and domain anyway.

### Values chosen without evidence

- `link-frequencies` lists only the main rates (rear 562 MHz, front 418 MHz). The 15 fps tables
  (rear 400 MHz, front 200 MHz) are left out; the front driver has no 200 MHz table, and for the
  rear one see the mode filtering in the S5K3L8 section.
- No `bus-type` on the endpoints (D-PHY is implied by `data-lanes`).
- PHY nodes without clocks or power domain: none is known. Stock pokes the blocks with the ISP
  clocks on, and the seninf driver powers a PHY only while it is runtime-resumed.

### Hardware status

Confirmed on 2026-11-27: with these nodes all five drivers probe, both sensors answer on i2c3,
and both capture paths run (rear on CSI0, mux 3 and camsv0; front on CSI1, mux 4 and camsv1).
Claiming all 21 larb2 ports from two devices works.

Not tested, or unknown: the pad drive strength against stock's, a sensor on CSI2, MCLK3 and its
pad, and which rail feeds the i2c3 pull-ups.
