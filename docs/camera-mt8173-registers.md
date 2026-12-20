# MT8173/MT8176 camera registers: seninf, CSI-2 receiver and CAMSV (Xiaomi Mi Pad 3)

A register-level description of the camera path of the MediaTek MT8173/MT8176 as built into the
Xiaomi Mi Pad 3 (cappu): the sensor interface (seninf) with its MIPI CSI-2 receivers (NCSI2), the
analog PHY blocks, the CAMSV capture units, and as much of ISP pass 1 as a fallback capture path
needs. It holds the address map, the registers with their fields and stock values, the bring-up
sequence, the buffer and interrupt protocol, what the hardware showed, and what is not established.

Method: the values come from the stock camera HAL libraries of the tablet (libcam.halsensor.so,
libcamdrv.so, libimageio.so, libimageio_plat_drv.so, libcam.iopipe.so, libcameracustom.so) and from
MediaTek's GPL kernel sources for this SoC. Names that neither gives are taken, where the tags say
so, from the public drivers for the MT8365 (the "ISP 3.0" seninf and camsv series posted upstream)
and the MT8183 (seninf RFC).

Status: sections 2 to 5 were first written from code alone, with nothing measured. The drivers of
section 6 were then written from them and run on the tablet (2026-11-27, kernel 7.4-rc3). Section 7
has the results, and the tables and the sequence carry a note starting "Hardware:" wherever the
tablet settled or contradicted a value. In short:

- Both sensors deliver frames through seninf and CAMSV: the S5K3L8 at 2048x1536 and 4208x3120, the
  S5K5E8 at 2592x1944, at 30 frames per second, and both at once.
- Two stock values keep the CAMSV DMA from writing anything. FB_NUM 0 in CAMSV_IMGO_FBC drops every
  frame, and the stock IMGO_SV_CON leaves MAX_BURST_LEN [31:28] at 0, with which the DMA issues no
  request.
- With PAK_SEL (unpacked output) the 10-bit samples arrive in bits [13:4] of a 16-bit word.
- Two-pixel mode works at 4208x3120 with the stock two-pixel values (4.9), the grab window counted
  in pixels.
- Mux 3 feeds CAMSV1 and mux 4 feeds CAMSV2.
- No hardware result is recorded for the pass-1 values (3.5, 4.10, 4.11).

Status tags:

- **K**: known. Named in GPL source, in a public driver or header, or in a log string of a library.
- **K~**: known by analogy. Name and bit are public for MT8365/MT8183, with the same placement and
  use here.
- **I**: inferred from use.
- **U**: unknown. A constant with no visible meaning.

The tags say where a name or a meaning comes from. A hardware result does not change a tag.

How sources are cited. halsensor = libcam.halsensor.so, camdrv = libcamdrv.so, imageio =
libimageio.so, plat_drv = libimageio_plat_drv.so, iopipe = libcam.iopipe.so. Functions carry the
names the libraries export. A seninf function named without a class (setMclk1, setSeninf1NCSI2,
setSV1Cfg and so on) is a member of SeninfDrvImp in libcam.halsensor.so. isp.c is
drivers/misc/mediatek/cameraisp/src/mt8173/camera_isp.c of the vendor kernel tree and isp.h is its
inc/camera_isp.h. kd_sensorlist.c, camera_hw/mt_cam.c and the two sensor drivers
(s5k3l8_mipi_raw/s5k3l8mipiraw_Sensor.c, s5k5e8yx_mipi_raw/s5k5e8yxmipiraw_Sensor.c) are under
drivers/misc/mediatek/imgsensor/src/mt8173/ of the same tree. "Vendor mt8173.dtsi" is
arch/arm64/boot/dts/mt8173.dtsi of that tree. "Mainline" is Linux 7.4-rc3. "Stock" is the software
the tablet ships with. The published drivers are named by file: mtk_seninf.c and mtk_seninf_regs.h
(drivers/media/platform/mediatek/seninf-mt8173/), mtk_camsv.c and mtk_camsv_regs.h
(drivers/media/platform/mediatek/camsv-mt8173/), phy-mtk-mipi-csi-mt8173.c (drivers/phy/mediatek/),
s5k3l8.c and s5k5e8.c (drivers/media/i2c/).

---------------------------------------------------------------------------------------------

## 1. The capture path

Sensor -> CSI-2 receiver (NCSI2, part of seninf) -> seninf mux -> CAMSV -> memory. Every register on
that path has a known offset and a stock value, and the bring-up has an observable at each step.

The stock system does not use this path. It runs the sensors into pass 1 of the ISP (TG1 -> raw
pipe -> IMGO) and never streams through CAMSV on this tablet: NormalPipe_FrmB_Thread::DmaCfg in
libcam.iopipe.so logs "camsv enque flow r not supported yet". No CAMSV value therefore had a
run-time trace, the routing of mux 3 to CAMSV1 was inferred from the virtual-channel branches of
HalSensor::seninfControl, and two of the stock CAMSV values turned out not to work (section 7).

What speaks for CAMSV (CAMSV1 at 0x15009000, fed from seninf mux 3) over pass 1:

1. Size and independence. CAMSV is about 20 registers: top (MODULE_EN, FMT_SEL, INT, SW_CTL, FBC,
   CLK_EN, PAK), its own TG and one write DMA. No command queue, no tuning, no tpipe, no shadow
   "inner" register bank, and it has its own interrupt line (GIC_SPI 214). Pass 1 needs the CAM top
   control, the SEL_GLOBAL set/clear ports, an LSCI dummy-buffer workaround that looks mandatory,
   and several unexplained writes (SEL_GLOBAL bit 14, 0x4170 = 0xF, "BYP" 0x40E4), and stock loads
   it through CQ0.
2. A public template. The MT8365 "ISP 3.0" camsv driver (posted upstream, v8 2025-01) has the same
   internal register layout, offset for offset, including the odd placement of the second DMA
   inside the first page. The seninf side has no such twin: the MT8365 seninf has a different
   address map.
3. Full resolution in one unit. 4208x3120 at 30 fps needs two-pixel mode (394 Mpix/s). CAMSV has it
   (TG DBL_DATA_BUS, PAK DBL_MODE, FMT_SEL bus size 3, mux PIX_SEL) and the MT8365 driver always
   runs two-pixel. On pass 1 the stock pipe switches to twin mode (raw and raw-D each writing half
   lines) for two-pixel raw unless a condition holds that was not traced.
4. Output format. Pass-1 IMGO only writes 8/10/12-bit MediaTek-packed data (libimageio.so rejects a
   16-bit container). CAMSV has PAK_SEL (MODULE_EN bit 3), which stock uses for "pure raw unpacked"
   16-bit output. Hardware: the samples sit at [13:4] of each word, which V4L2 can name as 14-bit
   Bayer without a new fourcc.

Pass 1 stays useful in two ways, neither of which has a recorded hardware result. Its TG1, which
stock does exercise, can be started without any DMA as an SOF/VSYNC witness for the seninf path, so
that a CAMSV failure can be told apart from a seninf failure (4.10). And pass-1 IMGO (larb2 port 0,
known) at 2048x1536 one-pixel is a fallback capture path (4.11). A pass-1 capture at one-pixel
resolutions carries more unknown constants than CAMSV, and at full resolution the twin-ISP question
of point 3 is open.

---------------------------------------------------------------------------------------------

## 2. Address map

| block | physical base / size used | contents | how known |
|---|---|---|---|
| imgsys config | 0x15000000 (CG at 0x000/0x004/0x008) | clock gates of the camera blocks | K: mainline clk-mt8173-img.c:14-31 |
| SMI larb2 | 0x15001000 | IOMMU master port gate | K: mainline mt8173.dtsi |
| CAM (pass 1) | 0x15004000 (DT reg 0x9000 long = ISP_ADDR) | CAM top 0x15004000, TG1 0x15004410, TG2 0x15006410, IMGO DMA 0x15007300 | K: vendor mt8173.dtsi:1681 |
| CAM inner copies | 0x1500D000 / E000 / F000 | latched copies of 0x15004000 / 6000 / 7000 | K: isp.c:342-345 |
| seninf | 0x15008000 (0x4000 mapped, registers used up to 0xEC4) | top 0x000-0x0FF, SENINFn at 0x100 + 0x400*(n-1), n = 1..4 | K: isp.c:132 SENINF_BASE_ADDR; SeninfDrvImp::init maps it |
| CAMSV1 | 0x15009000 top, 0x15009208 IMGO_SV DMA, 0x15009400 TG | | K: isp.c:284-308 (ISP_ADDR + 0x5004..0x5C4C) |
| CAMSV2 | 0x15009800 top, 0x15009228 IMGO_SV_D DMA (inside the CAMSV1 page), 0x15009C00 TG | | K: same |
| "MIPI-RX config" | 0x1500C000 | not used by any library; its role is taken by seninf+0x300/0x700/0xB00 | K (the kernel allows the map, isp.c:137); unused: SeninfDrvImp::init maps five ranges, none of them here |
| MIPI-RX analog | 0x10217000 CSI0, 0x10218000 CSI1, 0x10219000 CSI2 (0x1000 each) | one PHY block per CSI port | K base: isp.c:139; split: SeninfDrvImp::init (base +0 / +0x1000 / +0x2000) |
| topckgen | 0x10000000; CLK_CFG_2 at 0x10000060 | camtg_sel mux [2:0], gate bit 7 | K: mainline clk-mt8173-topckgen.c:544 |
| "GPIO" | 0x10002000; only 0x100020F0 used | MCLK pad drive per the library; identity on MT8173 unknown | I: SeninfDrvImp::init; not in mainline mt8173.dtsi |
| IOMMU (M4U) | 0x10205000 | | K: mainline mt8173.dtsi |
| i2c3 (camera bus) | 0x11010000, 400 kHz | | K: mainline mt8173.dtsi; vendor board DTS |

The TG block of a CAMSV unit has no register at its base (0x15009400): the first ones used are
0x410, 0x414, 0x418, 0x41C and 0x420 from the unit top.

Access model on stock: user space maps these ranges through /dev/camera-isp and writes them
directly. SeninfDrvImp::init maps ISP 0x15000000 + 0xA000 (which holds TG1 and CAMSV), seninf
0x15008000 + 0x4000, topckgen 0x10000000 + 0x100, analog 0x10217000 + 0x3000 and GPIO 0x10002000 +
0x1000. All register offsets in libimageio_plat_drv.so and libcamdrv.so are relative to 0x15000000
(IspDrvImp::init, readReg, writeReg). In this document every register is given as a full physical
address or as an offset from the block base named in the table heading.

Interrupts (vendor mt8173.dtsi:1688-1692, isp.c:11462-11478, all IRQ_TYPE_LEVEL_LOW): GIC_SPI 211
CAM0 (pass 1), 212 CAM1 and 213 CAM2 (mapped, unused on stock), 214 CAMSV1 ("CAMSV0" in the DT,
status 0x1500900C), 215 CAMSV2 (status 0x1500980C). No seninf interrupt is wired or used on stock
(the seninf status read in isp.c:9183-9200 is under `#if 0`).

---------------------------------------------------------------------------------------------

## 3. Register tables

### 3.1 seninf top (0x15008000)

| off | name | bits | meaning | tag | source |
|---|---|---|---|---|---|
| 0x000 | SENINF_TOP_CTRL | 10 | SENINF1_PCLK_EN; set whenever any MCLK is configured, never cleared | K~ (MT8365 header BIT(10)) | setMclk1 (also setMclk2, setMclk3) |
| | | 11 | SENINF2_PCLK_EN; same | K~ | same |
| | | other | not written; reset values U | U | |
| 0x008 | SENINF_TOP_MUX_CTRL | 3:0 | source SENINF of mux 1 (feeds TG1): 0 = SENINF1/CSI0, 1 = SENINF2/CSI1, 2 = SENINF3/CSI2, 3 = SENINF4 (parallel/serial) | name K~, values I | setSeninfTopMuxCtrl (index 0) |
| | | 7:4 | source of mux 2 (feeds TG2, pass-1 "_D") | I | index 1 |
| | | 11:8 | source of mux 3 (feeds CAMSV1). Hardware: confirmed | I (strong) | index 2; pairing in HalSensor::seninfControl |
| | | 15:12 | source of mux 4 (feeds CAMSV2). Hardware: confirmed | I (strong) | index 3 |
| | | 31:16 | written 0 by every call (the function keeps only [15:0]) | U | setSeninfTopMuxCtrl |
| 0x0C0-0x0E0 | N3D control/counters | | not needed; no overlap with MCLK/mux | U | setN3DCfg etc. |

Mux numbering: setSeninfTopMuxCtrl takes a 0-based index k, which is mux k+1 and nibble
[4k+3:4k]. This document counts muxes 1..4.

The pairing that gives mux 3 to CAMSV1: in the virtual-channel branches of HalSensor::seninfControl,
setSeninf3MuxCtrl goes with setSV1GrabRange, setSV1Cfg and setSV1ViewFinderMode, setSeninf4MuxCtrl
goes with the SV2 calls, and the top mux is set with setSeninfTopMuxCtrl(2, 0) and (3, 0). Mux 1
goes with TG1 and mux 2 with TG2.

There is no write to a "top cam mux" register (0x010) anywhere: the routing from mux to consumer is
fixed.

### 3.2 seninf per port (offsets for SENINF1; SENINF2 +0x400, SENINF3 +0x800, SENINF4 +0xC00)

SENINF4 has no CSI-2 receiver. TGn clock registers exist for n = 1..3 (0x200 / 0x600 / 0xA00).

| off (S1) | name | bits | meaning | tag | source |
|---|---|---|---|---|---|
| 0x100 | SENINF1_CTRL | 0 | SENINF_EN (stock sets it for ports 1..3 at init) | K~ | SeninfDrvImp::init; setSeninf1Ctrl |
| | | 15:12 | SENINF_SRC_SEL: 0 old CSI2 IP, 1 test model, 3 parallel, 4 serial, 8 NCSI2 (MIPI), 9/10/12 MIPI with virtual channels | name K~, values I | setSeninf1Ctrl; rewritten by setSeninf1NCSI2 |
| | | 30:28 | PAD2CAM_DATA_SEL: 0 for RAW10/RAW12 | name K~, value I | setSeninf1Ctrl |
| 0x120 | SENINF1_MUX_CTRL | 0 | SENINF_MUX_SW_RST (pulsed 1 -> 0 at the end of NCSI2 enable) | K~ | setSeninf1NCSI2 |
| | | 1 | SENINF_IRQ_SW_RST (same pulse) | K~ | same |
| | | 8 | SENINF_PIX_SEL: 1 = two-pixel output | K~ | setSeninf1MuxCtrl |
| | | 9 | SENINF_VSYNC_POL (= vsPol argument) | K~ | same |
| | | 10 | SENINF_HSYNC_POL (= hsPol argument) | K~ | same |
| | | 15:12 | SENINF_SRC_SEL (source type, 8 for NCSI2) | K~ | same |
| | | 21:16 | FIFO_PUSH_EN: 0x3F for raw MIPI (OR-ed in, not cleared first) | name K~, value U | same |
| | | 27:22 | FIFO_FLUSH_EN: 0x3B for raw MIPI | name K~, value U | same |
| | | 29:28 | FIFO_FULL_WR_EN: 1 (0 for JPEG) | K~ | same |
| | | 31 | SENINF_MUX_EN (stock sets it for all four muxes at init) | K~ | SeninfDrvImp::init, setSeninf1MuxCtrl |
| | | 30, 11, 7:0 | kept as found by the stock read-modify-write. Hardware: the register resets to 0x86DF0080 (bit 7 set), and streaming works with bit 7 left set | | setSeninf1MuxCtrl |
| 0x128 | SENINF1_INT (mux interrupt status) | 0..6 | OVERRUN, CRCERR, FSMERR, VSIZEERR, HSIZEERR, SENSOR_VSIZEERR, SENSOR_HSIZEERR | K | isp.c:280 ISP_REG_ADDR_SENINF1_INT; isp.h:263-269; never used on stock |
| 0x200 | SENINF_TG1_PH_CNT (MCLK1 control; TG2 0x600, TG3 0xA00) | 1:0 | TGCLK_SEL (name from sibling SoCs, not verified) = 1 always; the kernel resets the whole register to 0x00000001 at the last ISP release | value K, meaning U | setMclk1; isp.c:11183-11185 |
| | | 2 | CLKFL_POL (name from sibling SoCs, not verified) = (~CLKCNT) & 1 | I | setMclk1 |
| | | 6 | PAD_PCLK_INV = padPclkInv (0 on this board) | I | setMclk1 |
| | | 28 | CLKPOL = clkPol (0 on this board) | I (log "clkPol") | setMclk1 |
| | | 29 | MCLK output enable, set by the kernel as the last power-up step, with a user count | bit and use K | isp.c:12129-12218 ISP_MCLK1/2/3_EN (ISP_ADDR + 0x4200 / 0x4600 / 0x4A00); camera_hw/mt_cam.c:119-127 |
| | | 31 | PCEN, divider enable; set on first user, cleared on last | I (log "pcEn") | setMclk1 |
| | | 30, 27:7, 5:3 | untouched | U | |
| 0x204 | SENINF_TG1_SEN_CK (TG2 0x604, TG3 0xA04) | 5:0 | CLKFL = max(1, (CLKCNT+1)>>1); 0 on the last disable (setMclk1 only) | K (log "[SENINF_TG1_SEN_CK, CLKFL]") | setMclk1 |
| | | 13:8 | CLKRS = 0 | K~ | setMclk1 |
| | | 21:16 | CLKCNT = divider - 1; f_MCLK = f_camtg / (CLKCNT+1) | K~ (MT8365 review) | setMclk1 |
| 0x208 | SENINF_TG1_TM_CTL (per port +0x400) | 0 TM_EN, [7:4] TM_PAT, [15:8] TM_VSYNC, [23:16] TM_DUMMYPXL | test-pattern generator ("test model"), selected by SRC_SEL 1. Hardware: no output (section 7) | names K~ | setTG1_TM_Ctl |
| 0x20C | SENINF_TG1_TM_SIZE (per port +0x400) | [12:0] pixels, [28:16] lines | size of the test pattern | name K~, field order I | setTG1_TM_Ctl |
| 0x324 | MIPI_RX_CON24 (lane mux) | | never written: no lane swap or polarity configuration exists | name K~ | |
| 0x338 | MIPI_RX_CON38_CSI0 | 0 | calibration under software control (set before, cleared after; port 2 skips it) | name K~, meaning I | setSeninf1NCSI2 |
| | | 2 | start HS-RX offset calibration; left set | I | same |
| 0x33C | MIPI_RX_CON3C_CSI0 | all | = 0x00001541 (port 2 skips this write) | U | same |
| 0x344 / 0x348 | calibration status ("NCSI2Config Reg 0x44 / 0x48") | 0x344 bits 0, 16; 0x348 bits 0, 8 | stock logs "calibration failed" if (0x344 & 0x10001) == 0 or (0x348 & 0x101) == 0, and continues | I | same |
| 0x360 / 0x364 / 0x368 | old CSI2 IP CTRL / DELAY / INTEN | | only for MIPI_OPHY_CSI2 sensors (mipiType argument 1); not used on this board. Power-down clears 0x360 [4:0] | I | setSeninf1NCSI2 |
| 0x3A0 | SENINF1_NCSI2_CTL | 3:0 | DATA_LANE0..3_EN = (1 << lanes) - 1 | K~ (MT8365 SENINF_CSI2_CTL) | setSeninf1NCSI2 |
| | | 4 | CLOCK_LANE_EN | K~ | same |
| | | 7 | HSRX_DET_EN; cleared when the settle mode is manual (HSRXDE argument 1); reset value U | K~ | same |
| | | 16 | ED_SEL = packet header/ECC order (1 on both sensors) | K~ | same |
| | | 26 | always set | U | same |
| 0x3A4 | NCSI2_LNRC_TIMING (clock-lane timing) | | never written (reset value) | name K~ | absent from the whole library |
| 0x3A8 | SENINF1_NCSI2_LNRD_TIMING | 15:8 | DATA_SETTLE_PARAMETER = settle_ns * 400 / 1000 on port 1, * 346 / 1000 on ports 2 and 3; the whole register is written, so [7:0] (term) = 0 | field K~, scale I | same |
| 0x3AC | NCSI2_DPCM | | never written | name K~ | |
| 0x3B0 | SENINF1_NCSI2_INT_EN | 14:0, 31 | = 0x80007FFF: all enables; bit 31 = write-1-to-clear mode of the status (I) | I | same |
| 0x3B4 | SENINF1_NCSI2_INT_STATUS | mask 0xFB8 | "input has error" per the deskew code; cleared by writing 0x7FFF; bit names U. Hardware: reads 0x1004 while streaming cleanly (section 7) | I | autoDeskewCalibrationSeninf1 (never called) |
| 0x3B8 / 0x3BC | NCSI2_DGB_SEL / DBG_PORT | | debug select (0x12) / debug port (changes per packet/frame) | K (kernel dump isp.c:2687-2697) | autoDeskewCalibrationSeninf1 |
| 0x3D8 | SENINF1_NCSI2_HSRX_DBG | 4, 3:0 | force clock-lane / data-lane HS receivers on during calibration | name K~, meaning I | setSeninf1NCSI2 |
| 0x3DC / 0x3E4 | NCSI2_DI / DI_CTRL | | virtual-channel / data-type filters; only for VC source types; not used here | I | setSeninf1VC |

Per-port settle factor: 400 (CSI0) against 346 (CSI1, CSI2) is in the code (setSeninf2NCSI2
multiplies by 346). Why is U (likely different counter clocks).

### 3.3 MIPI-RX analog, one block per CSI port (CSI0 0x10217000, CSI1 0x10218000, CSI2 0x10219000)

All field meanings are inferred from write order and symmetry. Register names follow MediaTek's
MIPI_RX_ANAxx naming by offset only. The MT8365 CSI PHY (mainline phy-mtk-mipi-csi-0-5.c) is a
different generation and does not match.

| off | lane | bits | meaning | tag | source |
|---|---|---|---|---|---|
| 0x00 | clock lane | 0 | lane LDO output enable | I | setSeninf1NCSI2 |
| | | 3 | lane input select = MIPI receiver | I | same |
| | | 20, 24:21 | clock delay enable / 4-bit code (deskew) | I | autoDeskewCalibrationSeninf1 (never called) |
| 0x04, 0x08, 0x0C, 0x10 | data lanes 0..3 (CSI2: 0x04, 0x08 only) | 0, 3 | as clock lane | I | setSeninf1NCSI2 |
| | | 24, 28:25 | data delay enable / 4-bit code | I | autoDeskewCalibrationSeninf1 |
| 0x20 | common | 1:0 | bias / LDO core enable (set 3; power-down clears bit 0 only) | I | setSeninf1NCSI2 |
| 0x24 | common | 0 | band-gap enable (first, 30 us before the rest) | I | same |
| 0x4C, 0x50 | pads | 0, 6, 12, 18, 24 (mask 0x01041041) | per-pad GPIO mode, 1 = GPIO/parallel, 0 = MIPI; five pads per register | I | same; setSeninf4Parallel sets these on CSI1 |

CSI1's pads are SoC pins 47..56 (RDN0_A..RDP3_A), which double as the parallel-camera pins
(mainline pinctrl-mtk-mt8173.h:386-447). There is no pinctrl "MIPI" function: the pads are
switched to MIPI by clearing A+0x4C/0x50, not by pinctrl.

### 3.4 CAMSV1 (top 0x15009000, TG 0x15009400, DMA 0x15009208); CAMSV2 = top/TG +0x800, DMA 0x15009228

Top:

| off | name | bits | meaning / stock value | tag | source |
|---|---|---|---|---|---|
| 0x000 | CAMSV_MODULE_EN | 0 TG_EN, 2 PAK_EN, 3 PAK_SEL, 4 IMGO_EN, 30 DB_EN | packed RAW: 0x40000015; pure-raw unpacked 16-bit (also YUV/JPEG): 0x4000001D. PAK_SEL effect = bypass the packer (I); DB_EN effect = shadowed registers latch at SOF (I). Hardware: both values capture; with PAK_SEL each sample is at [13:4] of a 16-bit word | names K~ (MT8365) | imageio CamIOPipe::configPipe; plat_drv ISP_TOP_CTRL::_config |
| 0x004 | CAMSV_FMT_SEL | 2:0 | TG format: 0 RAW8, 1 RAW10, 2 RAW12, 3 YUV422 (K~); 4 RAW14, 7 JPEG (I) | | setSV1Cfg |
| | | 17:16 | input class: 0 Bayer, 1 YUV, 2 JPEG | I (the GPL ISR reads & 0x30000, isp.c:6655) | setSV1Cfg |
| | | 27:24 | IMGO bus size: 1 one-pixel raw, 3 two-pixel raw (bit 24 = IMGO_BUS_SIZE_16 K~; 3 = 32-bit I). Write mask 0x0F030000. Hardware: 3 works in two-pixel mode | | setSV1Cfg; CamIOPipe::configPipe |
| 0x008 | CAMSV_INT_EN | same map as the status | stock 0x481 = VS1 + TG_SOF1 + PASS1_DON (no error bits). Hardware: the error bits 0x000B0070 can be enabled as well | name K~, value K | plat_drv ISP_TOP_CTRL::_config; HwRWCtrl |
| 0x00C | CAMSV_INT_STATUS | 0 VS1, 1 TG_ST1, 2 TG_ST2, 3 EXPDON1, 4 TG_ERR, 5 TG_GBERR, 6 TG_DROP, 7 TG_SOF1, 10 PASS1_DON, 16 IMGO_ERR, 17 IMGO_OVERR, 19 IMGO_DROP | read-to-clear (I: no write-back in the GPL or MT8365 ISR). Hardware: clears on read | K isp.h:294-335 | isp.c:285, ISR 8663-8844 |
| 0x010 | CAMSV_SW_CTL | 0 IMGO_RST_TRIG, 1 IMGO_RST_ST, 2 SW_RST ("HW_RST") | reset: write 1, 0, (a poll of bit 1 that is a no-op bug), 4, 0 | K isp.c:286, 393-404, 3304-3312 | |
| 0x01C | CAMSV_IMGO_FBC | [3:0] FBC_CNT, 11 RCNT_INC, 14 FBC_EN, 15 LOCK_EN, [19:16] FB_NUM, [23:20] RCNT, [27:24] WCNT, [31:28] DROP_CNT | RCNT_INC is not self-clearing on CAMSV: pulse 1 then 0. Hardware: FB_NUM 0 drops every frame, with FBC_EN 0 as well | K isp.h:772-786; pulse K isp.c:5419-5432, 8789-8800 | |
| 0x020 | CAMSV_CLK_EN | 0 TG_DP_CLK_EN, 2 PAK_DP_CLK_EN, 15 DMA_DP_CLK_EN | stock 0x8005 when TG_EN | K~ | plat_drv ISP_TOP_CTRL::_config |
| 0x02C | (unnamed) | all | Hardware: reads 0x20130422 (version/date stamp) | | section 7 |
| 0x03C | CAMSV_PAK | [1:0] PAK_MODE 3 RAW8 / 2 RAW10 / 1 RAW12 / 0 RAW14; 2 PAK_DBL_MODE | RAW10 one-pixel 0x2, two-pixel 0x6 | K~ | CamIOPipe::configPipe |

TG (offsets from 0x15009000):

| off | name | bits | meaning | tag | source |
|---|---|---|---|---|---|
| 0x410 | CAMSV_TG_SEN_MODE | 0 CMOS_EN, 1 DBL_DATA_BUS_EN (two-pixel), 2 set by stock | bit 2 U | K~ / U | setSV1Cfg, setSV1ViewFinderMode |
| 0x414 | CAMSV_TG_VF_CON | 0 VFDATA_EN (start/stop), 1 single-shot (= !continuous), 12 set by stock | bit 12 U | K (isp.c:307, 4734) / I / U | setSV1ViewFinderMode; plat_drv ISP_TOP_CTRL::_enable, _disable |
| 0x418 | CAMSV_TG_SEN_GRAB_PXL | [14:0] start pixel, [30:16] end pixel (exclusive) | Hardware: counted in pixels in two-pixel mode too | I layout, K~ name | setSV1GrabRange |
| 0x41C | CAMSV_TG_SEN_GRAB_LIN | [12:0] start line, [28:16] end line | | I layout, K~ name | setSV1GrabRange |
| 0x420 | CAMSV_TG_PATH_CFG | [1:0] SEN_IN_LSB = 0, 4 JPEG | bit 12 is written by the MT8365 driver (0x1000), not by stock here; meaning U | I | setSV1Cfg |
| 0x424 | MEMIN_CTL | all | Hardware: 0x1430 at reset | name from the pass-1 TG layout | section 7 |
| 0x444 | FRM_CNT_ST | [3:0] | overrun frame count. Hardware: read 1 while the TG overran | name from the pass-1 TG layout | section 7 |
| 0x448 | FRMSIZE_ST | | | name from the pass-1 TG layout | section 7 |
| 0x44C | CAMSV_TG_INTER_ST | [23:16] logged by the ISR; [13:8] state | [23:16] U. Hardware: [13:8] = 1 when idle, as on the pass-1 TG | U | isp.c:8739; section 7 |

IMGO_SV DMA (offsets from 0x15009000; CAMSV2 +0x20):

| off | name | fields | tag | source |
|---|---|---|---|---|
| 0x208 | IMGO_SV_BASE_ADDR | buffer IOVA; shadowed, written for the next frame at SOF. Written by the kernel's RTBC code, not by DMAO_B::_config | K isp.c:294 | isp.c:4185-4190, 6627-6632 |
| 0x20C | IMGO_SV_OFST_ADDR | never written | I | plat_drv ISP_TOP_CTRL::_enable (read only) |
| 0x210 | IMGO_SV_XSIZE | [13:0] bytes per line - 1 | K isp.c:295, 6649 | plat_drv DMAO_B::_config |
| 0x214 | IMGO_SV_YSIZE | [12:0] lines - 1 | K isp.c:296, 6651 | DMAO_B::_config |
| 0x218 | IMGO_SV_STRIDE | [13:0] stride bytes, [17:16] BUS_SIZE, 19 BUS_SIZE_EN, [21:20] FORMAT, 23 FORMAT_EN, all from the caller's DMA configuration. Stock Bayer: stride \| 0x00010000 (BUS_SIZE 1, BUS_SIZE_EN 0). Hardware: that value works in one-pixel and two-pixel mode | K / K~ / I | DMAO_B::_config |
| 0x21C | IMGO_SV_CON | stock 0x08404080 ([7:0] FIFO_SIZE K~; [31:28] MAX_BURST_LEN K~; rest U). Hardware: bits [27:24] do not exist (the stock value reads back 0x00404080), and with MAX_BURST_LEN 0 the DMA issues no request. Working value: 0x80404080 | | DMAO_B::_config (the CAMSV case) |
| 0x220 | IMGO_SV_CON2 | stock 0x00808000 ([15:8] / [23:16] FIFO pre-ultra thresholds K~) | | same |
| 0x224 | IMGO_SV_CROP | [15:0] x, [31:16] y = crop_x \| crop_y << 16; stock 0 with no crop | I | same |

BUS_SIZE_EN is bit 19 in IMGO_SV_STRIDE and bit 24 in the pass-1 IMGO_STRIDE (3.5): the two DMA
engines differ. Stock writes 0 there in both.

mtk_camsv_regs.h uses 0x80404080 for IMGO_SV_CON (burst 8, as pass-1 IMGO 0x801010B0 and the MT8365
driver's 0x80000080) in place of the stock value.

### 3.5 Pass 1 (CAM top 0x15004000, TG1 0x15004410, IMGO 0x15007300): fallback path, summarised

Offsets from 0x15000000. Only the registers a one-pixel capture needs are listed.

| off | name | fields used | tag |
|---|---|---|---|
| 0x4004 | CAM_CTL_EN_P1 | bit0 TG1_EN (I), bit12 IMGO packer (I); DMX 1, OB 4, BNR 5, LSC 6, RPG 7, RRZ 8, RMX 9, BMX 11 (K, libcamdrv name strings). Pure raw one-pixel: 0x1001 | |
| 0x4008 | CAM_CTL_EN_P1_DMA | bit0 IMGO_EN (I) | |
| 0x4020 | CAM_CTL_CQ_EN | 0 to run without CQ | I |
| 0x4024 | CAM_CTL_SCENARIO | 6 | name K (log), value from stock |
| 0x4028 | CAM_CTL_FMT_SEL_P1 | [1:0] pixel id (K), [5:4] RRZO fmt, [15:12] IMGO fmt (K field; 1 = 10-bit), [18:16] TG fmt (I), bit24 two-pixel (I). RAW10 Gr one-pixel: 0x00011012 | |
| 0x4034 | CAM_CTL_SEL_P1 | bit6 IMGO_SEL 1 = pure raw (K isp.h:132) | |
| 0x4040 / 0x6040 / 0x7040 | SEL_GLOBAL / set / clear | bit5 DUAL_MODE (K); bit0 P1 double-buffer (I); bit14 always set (U) | |
| 0x4048 / 0x404C | INT_P1_EN (I) / INT_P1_STATUS (K) | 0 VS1, 4 TG1_ERR, 5 TG1_GBERR, 10 PASS1_DON, 12 SOF1, 20 IMGO_ERR, 30 DMA_ERR (K isp.h:41-73); stock EN 0x11481 | |
| 0x408C | CAM_CTL_SW_CTL | 0 SW_RST_TRIG, 1 SW_RST_STATUS, 2 HW_RST (K) | |
| 0x40F0 | CAM_CTL_IMGO_FBC | same layout as the CAMSV FBC (K); 0 was read as "FBC off, DMA writes every frame". That reading proved wrong on CAMSV (section 7) and is untested here | |
| 0x4410 | TG_SEN_MODE | 0, 2 set by setTg1ViewFinderMode; 1 two-pixel | I |
| 0x4414 | TG_VF_CON | 0 VFDATA_EN (K isp.c:272), 1 single-frame, 12 set (U) | |
| 0x4418 / 0x441C | TG_SEN_GRAB_PXL / LIN | PXL_S [14:0], PXL_E [30:16]; LIN_S [12:0], LIN_E [28:16] (K, libcamdrv name strings) | |
| 0x4420 | TG_PATH_CFG | bit4 JPEG, [1:0] 0 | I |
| 0x444C | TG_INTER_ST | [23:16] frame counter (K), [13:8] state, 1 = idle (I) | |
| 0x6414 | TG2_VF_CON | as TG_VF_CON, for TG2 (define ISP_ADDR + 0x2414 and ISP_TOP_CTRL::_enable). A comment in the GPL ISP_suspend says 0x150044B4; the comment is stale | |
| 0x7300..0x731C | IMGO BASE / OFST / XSIZE / YSIZE / STRIDE / CON / CON2 / CROP | XSIZE = bytes - 1, YSIZE = lines - 1, STRIDE = stride \| 1<<16 (BUS_SIZE_EN is bit 24 here), CON 0x801010B0 (U), CON2 0x00B0B000 (U), CROP 0 | |
| 0x726C..0x7284 | LSCI dummy | base = small buffer, XSIZE 7, YSIZE 0, CON 0x80000020, CON2 0x00202000 (stock workaround, I) | |

### 3.6 Clocks, pads, and the "GPIO" register

| register | bits | meaning | tag | source |
|---|---|---|---|---|
| topckgen 0x10000060 CLK_CFG_2 (camtg_sel) | [2:0] | parent: 0 clk26m, 1 univpll_d26 = 48 MHz, 2 univpll2_d2 = 208 MHz, 3 syspll3_d2, 4 syspll3_d4, 5 univpll1_d4 | K | mainline clk-mt8173-topckgen.c:118-125, 544 |
| | 7 | gate, 1 = off | K | same |
| imgsys 0x15000000 sta / 0x004 set / 0x008 clr | 0 LARB2_SMI, 5 CAM_SMI, 6 CAM_CAM, 7 SEN_TG (parent camtg_sel), 8 SEN_CAM, 9 CAM_SV (parent mm_sel), 11 FD | set = gate off, clr = ungate | K | mainline clk-mt8173-img.c:14-31 |
| 0x100020F0 | [7:6] MCLK1 drive, [3:2] MCLK2 drive, [6:5] MCLK3 drive (overlaps MCLK1: stale code); 0..3 = 2/4/6/8 mA | per the library; neither pinctrl driver knows this block; they put the drive of pins 39 and 41 at 0x10005B20 | I / U | setMclk1IODrivingCurrent, setMclk2IODrivingCurrent |

A kernel driver should not write 0x100020F0. The pads are muxed and driven through pinctrl:
functions MT8173_PIN_41_CMMCLK__FUNC_CMMCLK and MT8173_PIN_39_CM2MCLK__FUNC_CM2MCLK (mainline
mt8173-pinfunc.h:214, 225), drive strength 8 mA on pin 41 and 6 mA on pin 39 by the stock values.
The published board file (mt8176-xiaomi-cappu.dts) gives pin 39 8 mA, because that pad has 4/8/12/16
mA steps only. The vendor DTS has pinctrl states for both functions, but no stock kernel code
selects them: the bootloader's defaults or user space must have done it.

### 3.7 Sensor registers needed for bring-up

The full stock tables (init, firmware patch, modes) are in s5k3l8.c and s5k5e8.c.

| | rear S5K3L8 | front S5K5E8 |
|---|---|---|
| bus, address | i2c3, 7-bit 0x2d, 16-bit address, 16-bit data | i2c3, 7-bit 0x10, 16-bit address, 8-bit data |
| chip ID | 0x0000/0x0001 = 0x30C8 | 0x0000/0x0001 = 0x5E80 |
| stream | 0x0100 = 0x0100 (16-bit write) on, 0 off | 0x3C16 = 0, 0x3C0D = 4, 0x0100 = 1, 1 ms, 0x3C0D = 0 on; 0x0100 = 0 off |
| frame counter | 0x0005 (SMIA frame_count) | (SMIA 0x0005 likely; not used by stock) |
| test pattern | 0x0600 = 0x0308 plus writes to 0x3734 and to RAM 0x2000:0x1082. Hardware: colour bars | 0x0601: 1 solid, 2 colour bars, 3 fade |
| exposure / gain | 0x0202 lines (4..FLL-5); 0x0204 = 32*gain (1x..16x) | 0x0202/3 (2..FLL-6); 0x0204/5 = 32*gain |
| FLL / LLP | 0x0340 / 0x0342 | 0x0340/1 / 0x0342/3 |
| flip | 0x0101 bit0 H, bit1 V (changes the Bayer order) | same |
| continuous clock | 0xB0A0 = 0x7D (stock) | |
| never write | | 0x0107 (it holds the I2C address; stock moves the sensor to 0x2d with it on first open) |

Hardware: the colour bars of both sensors show Bayer order GRBG, black level 64 and the full
10-bit range.

### 3.8 One or two pixels per clock

A mux hands its capture unit one pixel per clock or two side by side (PIX_SEL), and the capture
unit has to be set the same way (CAMSV: TG DBL_DATA_BUS_EN, PAK_DBL_MODE, FMT_SEL bus size 3).
Stock decides in HalSensor::pixelModeArrange. For RAW sensors, two-pixel if

    (width * height / 1000) * fps > 300000

in unsigned integers with fps truncated, width and height being the sensor output size, or if the
caller sets twopixelOn.

| mode | kpixel x fps | result |
|---|---|---|
| S5K3L8 4208x3120 at 30 fps | 393840 | two-pixel |
| S5K3L8 2048x1536 at 30 fps | 94350 | one-pixel |
| S5K5E8 2592x1944 at 30 fps | 151140 | one-pixel |

twopixelOn is set by NormalPipe_FrmB::configPipe (libcam.iopipe.so) for pass-1 ports wider than
2304 pixels. That is a rule of the pass-1 pipe: on stock the front sensor at 2592x1944 runs
two-pixel for that reason, and on CAMSV it runs one-pixel. mtk_seninf.c applies the rate rule only
and reports the result to mtk_camsv.c.

---------------------------------------------------------------------------------------------

## 4. Bring-up sequence: rear S5K3L8 on CSI0 -> SENINF1 -> mux 3 -> CAMSV1

Values are concrete. "Stock" marks what the stock software does, in its order. "Driver" marks what
the published drivers do where stock has no CAMSV flow or where they differ. The sequence starts
with the 2048x1536 preview mode at 30 fps (one-pixel, 94 Mpix/s, same 1124 Mbps link rate as full
size, so the receiver settings are identical), then 4208x3120 at 30 fps two-pixel (4.9).

### 4.1 Power domain, clocks, IOMMU

1. Power domain MT8173_POWER_DOMAIN_ISP (mainline mt8173-power.h, = 2); larb2 (0x15001000) on
   through the SMI driver. Stock order: MM -> SMI common -> ISP power -> ISP clocks
   (isp.c:3104-3146).
2. Ungate the imgsys clocks. Stock enables all five together: CAM_SMI, CAM_CAM, SEN_TG, SEN_CAM,
   CAM_SV (isp.c:3160-3190). In mainline: CLK_IMG_CAM_SMI, CLK_IMG_CAM_CAM, CLK_IMG_SEN_TG,
   CLK_IMG_SEN_CAM, CLK_IMG_CAM_SV. The minimum set for CAMSV is U. Driver: mtk_seninf.c takes
   CAM_SMI, CAM_CAM, SEN_TG, SEN_CAM and camtg_sel; mtk_camsv.c takes CAM_SV, CAM_SMI, SEN_TG and
   SEN_CAM.
3. Reset CAMSV1. Stock does this when the first ISP user opens (libcamdrv.so IspDrvImp::init ->
   ISP_RESET_CAMSV): 0x15009010 = 0x1; = 0x0; = 0x4; = 0x0. Driver: mtk_camsv.c waits up to 1 ms
   for IMGO_RST_ST (bit 1) after the first write, and resets a unit only while the other one is
   not running, because the DMA registers of CAMSV2 sit in the page of CAMSV1.
4. IOMMU: the larb2 port of the CAMSV DMA is U (section 8). Stock puts every larb2 port except
   LCSO in virtual mode (libcamdrv.so IMemDrvImp::init). Driver: the device tree lists all 21
   larb2 ports for each CAMSV node (MMU_EN 0x1FFFFF), and mtk_camsv.c refuses to run without IOMMU
   translation. Hardware: capture works that way.

Observable: register read-back. The seninf and CAMSV registers read values other than 0xdeadbeef
once SEN_CAM and CAM_SV are on.

### 4.2 MCLK1 = 24 MHz on pad 41 (CMMCLK)

Stock order (libcam.halsensor.so HalSensor::powerOn -> setTgPhase ->
setMclk1(1, 1, 1, 0, 2, 0, 0)):

1. camtg_sel: parent univpll_d26 (48 MHz), enable. Stock: ioctl SET_MCLK_PLL {on 1, freq 1} ->
   clk_set_parent + clk_prepare_enable (kd_sensorlist.c:2872-2934, the parent at 2901).
   topckgen 0x10000060 [2:0] = 1, bit 7 = 0. One camtg_sel serves all three MCLK outputs.
2. SENINF_TG1_PH_CNT 0x15008200 |= 0x80000000 (PCEN).
3. SENINF_TOP_CTRL 0x15008000 |= 0x400, |= 0x800.
4. SENINF_TG1_SEN_CK 0x15008204 = 0x00010001 (CLKCNT 1 -> /2, CLKRS 0, CLKFL 1).
5. SENINF_TG1_PH_CNT: bit 2 = 0 (even divider), bit 28 = 0, bits [1:0] = 1, bit 6 = 0.
   With the unknown bits at 0: 0x80000001.
6. usleep(100).
7. Stock, in the kernel power list, as its last step: 0x15008200 |= 0x20000000 (bit 29) ->
   0xA0000001.

Divider rule for other rates (setTgPhase): source 48 MHz if 48000 % f_kHz == 0, else 208 MHz;
CLKCNT = min(round(src / f), 16) - 1. Driver: mtk_seninf.c keeps camtg_sel on 48 MHz and divides
by round(48 MHz / f), limited to 1..16; it does the steps above as clock prepare (2 to 6) and
clock enable (7).

Pad: pin 41 function 1 (CMMCLK), drive 8 mA (pinctrl).

Observable: clk_summary shows camtg_sel at 48 MHz and the MCLK at 24 MHz; 0x15008200 reads about
0xA0000001 (the unknown bits may differ) and 0x15008204 reads 0x00010001; 24 MHz on CMMCLK with
an oscilloscope. Which of bits 31 and 29 gates the pad is U: set both.

### 4.3 Sensor power and chip ID

Stock rear list (camera_hw/mt_cam.c:39-49), each step followed by its delay: RST (SoC GPIO15) low
1 ms -> AVDD VCAMA 2.8 V 1 ms -> DOVDD VGP2 1.8 V 1 ms -> DVDD VGP1 "1.2 V" 10 ms -> AFVDD VGP3
2.8 V 10 ms -> RST high 5 ms -> MCLK bit 29 1 ms; then 10 ms and the sensor open(). Power-off is
the list backwards. DVDD is 1.22 V in fact, the lowest step of MT6397 VGP1 (mainline
mt6397-regulator.c:126-128).

The stock order releases reset 1 ms before MCLK bit 29 is set, but after PCEN and the divider are
programmed. A mainline sensor driver normally enables MCLK before it releases reset. Hardware:
that order works (section 7). Driver: s5k3l8.c enables MCLK first and retries in the stock order
if the ID read fails.

VGP1 carries the vendor DTS comment "only for i2c#3": keep it on whenever i2c3 is used.

Observable: i2c3 at 7-bit 0x2d, 16-bit register 0x0000 = 0x30C8. The rear EEPROM at 0x50 answers
even without MCLK and is a first proof of module power.

### 4.4 Sensor init (streaming off)

Write the S5K3L8 sensor_init table: 413 writes including the 0x6028/0x602A/0x6F12 firmware patch,
ending with 0xB0A0 = 0x7D (continuous clock) and 0x0100 = 0. The preview mode table can follow
here without its final 0x0100 write. Stock writes the mode table only in 4.8, after the receiver
is configured, and the last write of the mode table is the stream-on. Driver: s5k3l8.c does as
stock, with the init table before the receiver comes up and the mode table at stream-on.

### 4.5 CSI0 receiver (PHY + NCSI2), stock order of setSeninf1NCSI2(0, 85, 0, 1, 3, 1, 1, 0, 1, 0)

The ten arguments, named from the function's own log lines:

| # | name | value | effect |
|---|---|---|---|
| 1 | TermDelay | 0 | logged only |
| 2 | SettleDelay | 85 | settle time in ns, into NCSI2_LNRD_TIMING |
| 3 | ClkTermDelay | 0 | logged only |
| 4 | Vsync | 1 | logged only |
| 5 | lane_num | 3 | lanes - 1; lane enables = (1 << (value + 1)) - 1 |
| 6 | NCSI2_en | 1 | 1 = power up and configure, anything else = power down |
| 7 | HeaderOrder | 1 | NCSI2_CTL bit 16 (ED_SEL) |
| 8 | MIPIType | 0 | 0 = NCSI2 IP, 1 = old CSI2 IP (registers at +0x360) |
| 9 | HSRXDE | 1 | 1 = manual settle mode: NCSI2_CTL bit 7 is cleared |
| 10 | dpcm | 0 | logged only (the DPCM register is never written) |

Stock (HalSensor::seninfControl) first powers down CSI0 and CSI1 by the disable path (4.12), so
the lane-enable OR below starts from 0.

A = 0x10217000, S = 0x15008000.

1. A+0x4C &= ~0x01041041; A+0x50 &= ~0x01041041 (pads to MIPI)
2. A+0x00, +0x04, +0x08, +0x0C, +0x10 |= 0x8 (lane input select; clock, then data 0..3)
3. A+0x24 |= 0x1 (band-gap); usleep(30)
4. A+0x20 |= 0x3 (bias/LDO core); usleep(1)
5. A+0x00..+0x10 |= 0x1 (lane LDOs)
6. Calibration: S+0x3D8 |= 0x10, |= 0x1, |= 0x2, |= 0x4, |= 0x8 (five writes, one bit each);
   S+0x338 |= 0x1; S+0x33C = 0x1541; S+0x338 |= 0x4; usleep(500); check that (S+0x344 & 0x10001)
   and (S+0x348 & 0x101) are both non-zero (stock only logs a failure); S+0x338 &= ~0x1;
   S+0x3D8 &= ~0x10, ~0x1, ~0x2, ~0x4, ~0x8.
7. SENINF1_CTRL 0x15008100: [15:12] = 8 (bit 0 already set; [30:28] = 0). Bits written: 0x00008001.
8. NCSI2_CTL 0x150083A0 &= ~0x80 (manual settle mode)
9. NCSI2_LNRD_TIMING 0x150083A8 = 0x00002200 (settle 85 ns * 400 / 1000 = 34)
10. NCSI2_CTL 0x150083A0 |= 0x0401001F (4 data lanes, clock lane, ED_SEL, bit 26)
11. NCSI2_INT_EN 0x150083B0 = 0x80007FFF
12. SENINF1_MUX_CTRL 0x15008120: write (v | 3), then (v & ~3) (mux and IRQ reset pulse, no delay)

The calibration lives in the seninf block S, not in the analog block. On CSI2 (A = 0x10219000) the
lane-select and lane-LDO steps cover A+0x00..0x08 only (clock and two data lanes).

Where the argument values come from: settle 85 for every mode, 4 lanes, NCSI2, manual settle, ECC
order 1 (s5k3l8mipiraw_Sensor.c:95-279, 1882-1886). HSRXDE is the sensor's SettleDelayMode = 1
because the source type is plain 8: PDAF_Support is 1, not 2, and HDRMode is 0, so no
virtual-channel source type is chosen. In its virtual-channel branches seninfControl passes 0
there and bit 7 is left alone. Only the debug property debug.senif.pdafmode would change the
choice.

Driver: phy-mtk-mipi-csi-mt8173.c does steps 1 to 5 as PHY power-on (and the analog part of 4.12 as
power-off). mtk_seninf.c does steps 6 to 12, with these differences: it writes SENINF1_CTRL (EN,
source 8, PAD2CAM 0) before the PHY comes up and again at step 7; at step 8 it clears the lane
enables [4:0] together with bit 7, in place of the preceding power-down of both ports; and after
step 11 it writes NCSI2_DGB_SEL 0x150083B8 = 0x12.

Observable (needs the sensor streaming, so after 4.8): calibration status bits set; SENINF1_INT
0x15008128 error bits 0..6 stay 0; NCSI2_INT_STATUS 0x150083B4 & 0xFB8 == 0; NCSI2_DBG_PORT
0x150083BC changes (with DGB_SEL 0x150083B8 = 0x12).

### 4.6 Mux 3 -> CAMSV1

1. SENINF3_MUX_CTRL 0x15008920: MUX_EN, FIFO_FULL_WR_EN 1, FLUSH 0x3B, PUSH 0x3F, SRC_SEL 8,
   HSYNC_POL 0, VSYNC_POL 0, PIX_SEL 0 = bits 0x9EFF8000. Stock read-modify-writes and leaves bits
   30, 11 and [7:0] as found. Stock function: setSeninf3MuxCtrl(0, 0, 8, 1, 0). Both sensors
   report sync polarity LOW = 1, so the polarity arguments are 0.
2. SENINF3_CTRL 0x15008900: EN is already set by init. Whether SENINFn_CTRL also qualifies mux n
   is U. In its virtual-channel path stock writes setSeninf1Ctrl(pad, 8) and also
   setSeninf3Ctrl(pad, 9) / setSeninf4Ctrl(pad, 10) while muxes 3 and 4 are routed to SENINF1 by
   setSeninfTopMuxCtrl(2, 0) / (3, 0); in the sub-sensor path it uses setSeninf2Ctrl with mux 1.
   So CTRL belongs to the port, but stock also programs the CTRL whose number matches the consumer
   mux in the VC case. Driver: mtk_seninf.c writes SENINF3_CTRL [15:12] = 8, [30:28] = 0 when mux 3
   takes another port's data (harmless: CSI2 is unused), and leaves SENINF4_CTRL alone for mux 4.
3. SENINF_TOP_MUX_CTRL 0x15008008 [11:8] = 0 (SENINF1). Stock sets the top mux last, after the
   NCSI2 mux reset pulse; keep that order. The function writes [31:16] = 0.
4. Pulse SENINF3_MUX_CTRL bits [1:0]. Stock pulses only the mux of the NCSI2 port, which is mux 1
   for SENINF1. With CAMSV the consumer mux is 3. Driver: mtk_seninf.c pulses both, mux 1 at 4.5
   step 12 and mux 3 here.

Driver: mtk_seninf.c does step 1 before the receiver is started (4.5) and steps 2 to 4 after it.

### 4.7 CAMSV1 configuration (VF off), preview 2048x1536 RAW10 one-pixel

Stock order (plat_drv ISP_TOP_CTRL::_config, CAMSV path; setSV1* for the TG; plat_drv
DMAO_B::_config, CAMSV case):

| step | register | value |
|---|---|---|
| 1 | INT_EN 0x15009008 | \|= 0x481 (VS1, SOF1, PASS1_DON). Driver: 0x000B04F1, the error bits 0x000B0070 added |
| 2 | TG_VF_CON 0x15009414 | &= ~0x2 |
| 3 | MODULE_EN 0x15009000 | 0x40000015 (packed) or 0x4000001D (unpacked 16-bit). Driver: 0x4000001D only |
| 4 | CLK_EN 0x15009020 | 0x8005 |
| 5 | PAK 0x1500903C | [2:0] = 0x2 (RAW10, one-pixel) |
| 6 | FMT_SEL 0x15009004 | (v & ~0x0F030007) \| 0x01000001 (bus 1, Bayer, RAW10) |
| 7 | TG_SEN_MODE 0x15009410 | bit1 = 0; then \|= 0x1, \|= 0x4 -> 0x5 |
| 8 | TG_SEN_GRAB_PXL 0x15009418 | 0x08000000 (0 .. 2048) |
| 9 | TG_SEN_GRAB_LIN 0x1500941C | 0x06000000 (0 .. 1536) |
| 10 | TG_PATH_CFG 0x15009420 | [1:0] = 0, bit4 = 0 |
| 11 | TG_VF_CON 0x15009414 | \|= 0x1000; bit1 = 0 (continuous); bit0 stays 0 |
| 12 | IMGO_SV_XSIZE 0x15009210 | packed: 2560 - 1 = 0x9FF (unpacked: 4096 - 1 = 0xFFF) |
| 13 | IMGO_SV_YSIZE 0x15009214 | 0x5FF |
| 14 | IMGO_SV_STRIDE 0x15009218 | packed: 0x00010A00 (unpacked: 0x00011000) |
| 15 | IMGO_SV_CON 0x1500921C | stock 0x08404080. Hardware: nothing is written with it; use 0x80404080 |
| 16 | IMGO_SV_CON2 0x15009220 | 0x00808000 |
| 17 | IMGO_SV_CROP 0x15009224 | 0 |

Packed line size rule (libimageio.so _queryXsize_imgo): width rounded up to even; bytes =
((w * bits + 7) >> 3) rounded up to even, the width reduced by 2 until bytes % 4 == 0; XSIZE =
bytes - 1. Unpacked lines are 2 bytes per pixel; mtk_camsv.c keeps the width even, so that a line
is a whole number of 32-bit words.

### 4.8 Buffers, then stream on

Stock order: receiver and TG configured (4.5 to 4.7) -> sensor mode table with the stream-on last
(ImgSensorDrv::setScenario -> X_CONTROL) -> later the capture start sets VF_EN.

1. Queue n buffers (n <= 15). For the first, IMGO_SV_BASE_ADDR 0x15009208 = IOVA (the stock kernel
   writes it directly while VF is off, isp.c:4185-4190). IMGO_FBC 0x1500901C: FB_NUM [19:16] = n,
   then |= 0x4000 (FBC_EN) (libcamdrv.so _updateEnqCqRingBuf). Hardware: FB_NUM must not be 0.
   Driver: mtk_camsv.c writes FB_NUM 1, then FBC_EN, and gives the credit back at every PASS1_DON
   (5.1).
2. Sensor: preview mode table, last write 0x0100 = 0x0100.
3. Clear stale status: read 0x1500900C.
4. TG_VF_CON 0x15009414 |= 0x1 (VFDATA_EN) (plat_drv ISP_TOP_CTRL::_enable).

Observables: (a) sensor register 0x0005 counts at about 30 Hz; (b) /proc/interrupts for SPI 214
rises at frame rate; 0x1500900C shows VS1 (bit 0) and SOF1 (bit 7), with TG_ERR/GBERR (4/5) zero;
(c) PASS1_DON (bit 10) once per frame, no IMGO_ERR/OVERR (16/17), no IOMMU fault (a fault would
name the larb2 port); the buffer contents change; with the front sensor, colour bars (0x0601 = 2)
are recognisable.

### 4.9 Full size 4208x3120 at 30 fps (two-pixel)

Sensor: the capture-30 table (4208x3120, FLL 3234, 1124 Mbps, same receiver values as 4.5).
Changes against 4.6 and 4.7: SENINF3_MUX_CTRL = 0x9EFF8100 (PIX_SEL); TG_SEN_MODE = 0x7
(DBL_DATA_BUS); FMT_SEL = 0x03000001; PAK = 0x6; GRAB_PXL = 0x10700000; GRAB_LIN = 0x0C300000;
XSIZE = 0x148B (5260 - 1), YSIZE = 0xC2F, STRIDE = 0x0001148C (unpacked: XSIZE 0x20DF, STRIDE
0x000120E0). Stock passes pixel counts for the grab window in two-pixel mode. Bandwidth is about
0.5 GB/s packed.

Hardware: this works unpacked, with the IMGO_SV_CON and FBC values of 4.7 and 4.8. The grab window
counts pixels, not pairs; FMT_SEL bus size 3 goes with STRIDE BUS_SIZE 1 and BUS_SIZE_EN 0; the
pixels of each pair are in order.

### 4.10 Cross-check with the pass-1 TG1 (the path stock exercises), no DMA

To separate seninf problems from CAMSV problems: additionally SENINF_TOP_MUX_CTRL [3:0] = 0,
SENINF1_MUX_CTRL as in 4.6 step 1 at 0x15008120, and TG1 as stock (setTg1Cfg, setTg1GrabRange,
setTg1ViewFinderMode): 0x15004410 = 0x5, 0x15004028 [18:16] = 1, 0x15004420 [1:0] = 0,
0x15004418 = 0x08000000, 0x1500441C = 0x06000000, 0x15004414 |= 0x1000; EN_P1 0x15004004 = 0x1,
EN_P1_DMA 0x15004008 = 0; INT_P1_EN 0x15004048 = 0x1001; then 0x15004414 |= 1. Observable:
INT_P1_STATUS 0x1500404C VS1/SOF1 bits (SPI 211), TG_INTER_ST 0x1500444C [23:16] counting.
EN_P1 bit 0 = TG1_EN is inferred.

### 4.11 Fallback capture: pass-1 IMGO at 2048x1536

Reset 0x1500408C (|= 1; poll bit 1; = 4; &= ~7); TG1 as 4.10; 0x15007040 = 0x3; 0x15006040 =
0x4000; 0x15004024 = 0x6; 0x15004004 = 0x1001; 0x15004008 = 0x1; 0x15004028 = 0x00011012;
0x15004034 = 0x40; 0x150040E4 = 0; 0x15004020 = 0; 0x150040F0 = 0; LSCI dummy (0x1500726C = buffer,
0x15007274 = 7, 0x15007278 = 0, 0x15007280 = 0x80000020, 0x15007284 = 0x00202000); IMGO 0x15007300 =
IOVA (larb2 port 0, M4U_PORT_IMGO), 0x15007308 = 0x9FF, 0x1500730C = 0x5FF, 0x15007310 = 0x00010A00,
0x15007314 = 0x801010B0, 0x15007318 = 0x00B0B000, 0x1500731C = 0; 0x15004048 = 0x1401; read
0x1500404C; 0x15006040 = 0x1; 0x15004414 |= 1. ISR: next buffer into 0x15007300 at SOF1; the frame
is complete at PASS1_DON. The output is MediaTek-packed RAW10.

0x150040F0 = 0 rests on the reading "FBC off, DMA writes every frame", which was wrong on CAMSV
(section 7). It is untested on pass 1.

### 4.12 Stop and power-down

CAMSV (plat_drv ISP_TOP_CTRL::_disable, CAMSV path): wait for PASS1_DON, TG_VF_CON &= ~1,
IMGO_FBC &= ~0x4000. Stock leaves MODULE_EN and CMOS_EN set; the MT8365 driver clears CMOS_EN too.
Driver: mtk_camsv.c waits up to 250 ms for the frame in flight, clears VFDATA_EN, stops the
source, then clears CMOS_EN and FBC_EN, writes MODULE_EN = 0 and INT_EN = 0, resets the unit if
the other one is idle, and reads INT_STATUS.

Sensor: 0x0100 = 0. Stock never writes stream-off (both close() functions are empty). Driver:
s5k3l8.c and s5k5e8.c do.

CSI0 power-down (setSeninf1NCSI2 with the enable argument 0; no delays): S+0x3A0 &= ~0x1F;
S+0x360 &= ~0x1F; A+0x24 &= ~1; A+0x20 &= ~1; A+0x00..0x10 &= ~1; A+0x4C |= 0x01041041,
A+0x50 |= 0x01041041; A+0x00..0x10 &= ~8.

MCLK off. Stock: the kernel clears bit 29 first in the reversed power list, then user space calls
setMclk1(0, ...): PH_CNT &= ~0x80000000, SEN_CK CLKFL = 0, camtg_sel disable.

### 4.13 Front S5K5E8: what differs

| item | front value |
|---|---|
| MCLK | MCLK2: setMclk2(1,1,1,0,2,0,0): 0x15008600 PH_CNT (bit 31, [1:0] = 1, kernel bit 29), 0x15008604 SEN_CK = 0x00010001; pad pin 39 CM2MCLK function 1, drive 6 mA on stock (8 mA in the published board file, see 3.6) |
| power | PDN (MT6397 GPIO20) low 1 ms -> RST (MT6397 GPIO15) low 1 ms -> AVDD 1 ms -> DOVDD 1 ms -> DVDD 1 ms -> PDN high 1 ms -> RST high 1 ms -> MCLK 1 ms; no AFVDD. Driver: s5k5e8.c keeps this order, with the divider and PCEN set before the list and bit 29 last |
| I2C | 7-bit 0x10, 8-bit data; chip ID 0x5E80; do not write 0x0107 |
| CSI port | CSI1: A = 0x10218000, seninf registers +0x400: SENINF2_CTRL 0x15008500, MUX 0x15008520, NCSI2 0x150087xx |
| receiver | setSeninf2NCSI2(0, 85, 0, 1, 1, 1, 1, 0, 1, 0); settle 85 and the other values from s5k5e8yxmipiraw_Sensor.c:61-128. Same analog steps on A (all five lane registers are written even with 2 lanes). Calibration differs: only 0x15008738 \|= 4 (no CON38 bit 0, no CON3C = 0x1541); status at 0x15008744 / 0x15008748. 0x150087A0 &= ~0x80; 0x150087A8 = 0x00001D00 (85 * 346 / 1000 = 29); 0x150087A0 \|= 0x04010013 (2 lanes); 0x150087B0 = 0x80007FFF; pulse 0x15008520 [1:0] |
| mux to CAMSV1 | SENINF_TOP_MUX_CTRL [11:8] = 1; SENINF3_MUX_CTRL 0x9EFF8000 |
| modes | 2592x1944 at 30 fps (836 Mbps, link 418 MHz, 151 Mpix/s: one-pixel is enough) and 1296x972 at 30 fps |
| CAMSV full 2592x1944 one-pixel | SEN_MODE 0x5, GRAB_PXL 0x0A200000, GRAB_LIN 0x07980000, FMT_SEL 0x01000001, PAK 0x2, XSIZE 0xCA7 (3240 - 1), YSIZE 0x797, STRIDE 0x00010CA8 (unpacked, by the rule of 4.7: XSIZE 0x143F, STRIDE 0x00011440) |
| CAMSV 1296x972 | GRAB_PXL 0x05100000, GRAB_LIN 0x03CC0000, XSIZE 0x653 (1620 - 1), YSIZE 0x3CB, STRIDE 0x00010654 (unpacked, by the rule of 4.7: XSIZE 0xA1F, STRIDE 0x00010A20) |

The stock setSeninf2NCSI2 has two offset slips: its power-down clears 0x360 (the SENINF1 register)
where 0x760 is meant, and its old-CSI2 branch writes 0x768 = 0x368 | 0xF. Neither matters on this
board.

Both sensors at once: rear on CAMSV1 (mux 3, [11:8] = 0), front on CAMSV2 (mux 4 0x15008D20,
[15:12] = 1, CAMSV2 at 0x15009800 / 0x15009C00 / DMA 0x15009228, SPI 215). camtg_sel is shared:
both sensors at 24 MHz from 48 MHz is consistent. Hardware: both streams run at once that way.

---------------------------------------------------------------------------------------------

## 5. Buffer and interrupt protocol

### 5.1 CAMSV (the stock kernel's RTBC code and the MT8365 driver agree)

- IMGO_SV_BASE_ADDR is double-buffered: the value written during frame N is used for frame N+1.
  The GPL ISR writes ring[WCNT % FB_NUM] at TG_SOF1 (isp.c:6627-6632; "camsv support no inner
  address", isp.c:6645). Before VF_EN the first buffer is written directly.
- FBC: FB_NUM = buffers owned by the hardware, FBC_EN = 1. The hardware increments WCNT at each
  PASS1_DON and drops a frame (DROP_CNT, IMGO_DROP) when FBC_CNT reaches FB_NUM. Returning a
  buffer: an RCNT_INC pulse (write 1, then 0) on CAMSV. The stock kernel defers the pulse to the
  next SOF when VF is on (isp.c:5419-5432, 8789-8800).
- ISR (SPI 214): read IMGO_FBC and BASE_ADDR, then INT_STATUS (the read clears it). PASS1_DON ->
  the buffer that was current is complete. TG_SOF1 -> timestamp; program the next buffer address;
  check for a "lost done" (FB_NUM == FBC_CNT). VS1 = vertical sync. The errors (TG_ERR, TG_GBERR,
  TG_DROP, IMGO_ERR, IMGO_OVERR, IMGO_DROP) are only logged on stock.
- Hardware: the variant first assumed here (FBC_EN 0 and FB_NUM 0, the DMA writing every frame)
  does not work. With FB_NUM 0 the unit drops every frame (IMGO_DROP at once, no byte written),
  with FBC_EN 0 as well. What works: FB_NUM 1, then FBC_EN, and an RCNT_INC pulse at every
  PASS1_DON to give the credit back.
- Driver: mtk_camsv.c runs on that one credit. At TG_SOF1 the buffer latched by the hardware
  becomes the current one and the next queued buffer is written to BASE_ADDR; with nothing queued
  the same buffer stays programmed and its frame is dropped at PASS1_DON. At PASS1_DON the driver
  pulses RCNT_INC at once and completes the current buffer. It reads INT_STATUS only.

### 5.2 Pass 1 (for reference)

INT_P1_STATUS 0x1500404C is read-to-clear (I). PASS1_DON marks the slot filled; SOF1 latches the
frame information from the inner copies at 0x1500D000 and up, and pulses a pending RCNT_INC
(self-clearing on pass 1). Stock loads each next IMGO_BASE_ADDR through a circular CQ0C descriptor
ring triggered by IMGO done (CQ_EN bit 21/26, 0x150040B4); a driver can write 0x15007300 at SOF1
instead.

---------------------------------------------------------------------------------------------

## 6. How the published drivers map this onto V4L2 and the device tree

| item | value |
|---|---|
| power domain | `power-domains = <&spm MT8173_POWER_DOMAIN_ISP>` for seninf and camsv |
| seninf clocks | CLK_IMG_CAM_SMI, CLK_IMG_CAM_CAM, CLK_IMG_SEN_TG (its parent is camtg_sel), CLK_IMG_SEN_CAM, and CLK_TOP_CAMTG_SEL with assigned parent CLK_TOP_UNIVPLL_D26. The minimum set is not known |
| camsv clocks | CLK_IMG_CAM_SV (parent mm_sel, 400 MHz), CLK_IMG_CAM_SMI, CLK_IMG_SEN_TG, CLK_IMG_SEN_CAM |
| MCLK | seninf is a clock provider (#clock-cells = 1): index 0 MCLK1 (TG1 registers 0x200/0x204, pad 41), 1 MCLK2 (0x600/0x604, pad 39), 2 MCLK3 (0xA00/0xA04, pad U). Rate = camtg / (CLKCNT+1); prepare = PCEN + divider + TOP_CTRL bits 10/11; enable = bit 29. It works before streaming, for the sensor probe |
| PHY | one generic PHY per analog block (0x10217000 / 0x10218000 / 0x10219000) doing the power-up and power-down of 3.3; the calibration stays in seninf, because it uses seninf registers. `num-lanes` is 4 for CSI0 and CSI1 and 2 for CSI2, a property of the block, so all five lane registers are written on CSI1 as stock does |
| IRQs | camsv0: GIC_SPI 214, camsv1: GIC_SPI 215, IRQ_TYPE_LEVEL_LOW; pass 1: 211. seninf: none |
| IOMMU | pass-1 IMGO = M4U_PORT_IMGO (larb2 port 0), IMGO_D = port 5 (mainline mt8173-larb-port.h). CAMSV: U; each camsv node lists all 21 larb2 ports |
| register windows | each camsv node has a "camsv" window (unit top and TG) and a "dma" window (0x20 bytes at 0x15009208 or 0x15009228); the "dma" window of camsv1 lies inside the "camsv" window of camsv0 |
| pins | MT8173_PIN_41_CMMCLK__FUNC_CMMCLK and MT8173_PIN_39_CM2MCLK__FUNC_CM2MCLK, 8 mA each; i2c3 SDA3/SCL3 pins 106/107 |
| regulators | vdda = MT6397 VCAMA 2.8 V; vddio = VGP2 1.8 V (p2 boards such as this one; the stock kernel takes VGP5 on p1 boards); vddd = VGP1 1.22 V; afvdd = VGP3 2.8 V (rear only) |
| GPIOs | rear reset SoC GPIO15 active low; front reset MT6397 GPIO15 active low, front powerdown MT6397 GPIO20 active low |
| sensor formats | MEDIA_BUS_FMT_SGRBG10_1X10 for both at the default flips; link-frequencies rear 562000000 (400000000 for the 15 fps table), front 418000000 |
| capture formats | unpacked 16-bit through PAK_SEL, offered as 14-bit Bayer (V4L2_PIX_FMT_SGRBG14 and the three other orders), bytesperline = 2 * width. The packed output is not offered: it is MediaTek packing with no mainline fourcc (the MT8365 series proposes MTISP formats) |

Media graph: s5k3l8 -> seninf pad 0 (CSI0, 4 lanes); s5k5e8 -> seninf pad 1 (CSI1, 2 lanes); seninf
pad 5 (mux 3) -> camsv0 -> video node; seninf pad 6 (mux 4) -> camsv1 -> video node. Pad 2 is CSI2,
and pads 3 and 4 are mux 1 and mux 2 (TG1 and TG2 of pass 1), left unconnected. seninf is one
subdevice with these seven pads and owns the media device; each CAMSV unit is a subdevice (sink
pad from seninf, source pad to memory) with its own capture video node on vb2-dma-contig.

Routing in mtk_seninf.c: the n-th mux that has a capture unit attached takes the n-th CSI port
with an enabled link. With both sensors linked, CSI0 feeds mux 3 and CSI1 feeds mux 4; a single
linked sensor feeds mux 3.

Pixel mode: mtk_seninf.c applies the rule of 3.8 to the sensor's format, pixel rate and minimum
blanking, and reports the result as the width of the parallel bus of the mux pad (10 or 20 bits).
mtk_camsv.c reads that before it starts the mux and sets TG, PAK and FMT_SEL to match.

The rear module also has an EEPROM at 0x50 and a VCM at 0x0e on i2c3. The published device tree
does not describe them.

Bindings and nodes in the kernel branch: Documentation/devicetree/bindings/media/
mediatek,mt8173-seninf.yaml and mediatek,mt8173-camsv.yaml, bindings/phy/
mediatek,mt8173-mipi-csi-rx-phy.yaml, bindings/media/i2c/samsung,s5k3l8.yaml and
samsung,s5k5e8.yaml; the nodes are in arch/arm64/boot/dts/mediatek/mt8173.dtsi (disabled there)
and mt8176-xiaomi-cappu.dts.

---------------------------------------------------------------------------------------------

## 7. Hardware results (2026-11-27, Mi Pad 3, kernel 7.4-rc3 with the published drivers)

Frames come through seninf -> CAMSV. Checked with the sensors' colour bars (S5K5E8 test pattern
2; S5K3L8 vendor pattern 0x0308, which is also colour bars): Bayer order GRBG, black level 64,
full 10-bit range.

What the stock values got wrong (CAMSV is a path stock never runs here):

1. FB_NUM 0 drops every frame, with FBC_EN 0 as well: IMGO_DROP at once, no byte written. The
   reading "FBC off, the DMA writes every frame" was wrong. Working: FB_NUM 1, then FBC_EN, and an
   RCNT_INC pulse (1 then 0) at every PASS1_DON to give the credit back.
2. IMGO_SV_CON bits [27:24] do not exist (the stock 0x08404080 reads back 0x00404080).
   MAX_BURST_LEN is [31:28], as on the MT8365 and on pass-1 IMGO (0x801010B0). Burst 0 keeps the
   DMA from issuing any request: larb2 SMI_LARB_STAT (0x15001000) stays 0, the TG overruns (TG_ERR;
   TG_FRM_CNT_ST 0x444 [3:0] = 1) and, unpacked, IMGO_OVERR fires about every 54 us. Working:
   0x80404080.

What was settled:

- Output layout. PAK_SEL (unpacked) writes the 10 bits at [13:4] of each 16-bit word (black 64
  reads 1024): a 14-bit sample, V4L2_PIX_FMT_SGRBG14. The packed output also works (2560 bytes per
  line at 2048 wide); its bit order is still unchecked and mainline has no fourcc for it.
- Two-pixel mode. 4208x3120 at 30 fps works with the grab window in pixels (0x10700000), FMT_SEL
  0x03000001, PAK 0x6, mux 0x9EFF8100, and STRIDE BUS_SIZE 1 with BUS_SIZE_EN 0. The pixels of a
  pair are in order.
- Throughput. Unpacked frames of 26.3 MB at 30 fps (790 MB/s) together with the front sensor at
  2592x1944 at 30 fps on CAMSV2, with no error.
- Routing. Mux 3 feeds CAMSV1 and mux 4 feeds CAMSV2 (both streams at once).
- INT_STATUS clears on read (level interrupt, no retrigger). The error bits 0x000B0070 in INT_EN
  are harmless and make TG and IMGO errors visible; without them only VS1 and SOF1 showed.
- Sensor power. The usual mainline order (MCLK before reset release) works for the S5K3L8:
  s5k3l8.c uses it and keeps the stock order as a retry. The notes of the test say the same of
  the S5K5E8, but s5k5e8.c as published runs the stock order (4.13), so that is the order its
  results stand for.
- IOMMU, in part. Claiming all 21 larb2 ports works (MMU_EN 0x1FFFFF). The port of the CAMSV DMA
  itself is still unknown.

New observations:

- CAMSV +0x02C reads 0x20130422 (version/date stamp).
- The CAMSV TG layout matches the pass-1 TG: 0x424 MEMIN_CTL (0x1430 at reset), 0x444 FRM_CNT_ST
  ([3:0] overrun frame count), 0x448 FRMSIZE_ST, 0x44C INTER_ST ([13:8] = 1 idle).
- SENINFn_MUX_CTRL resets to 0x86DF0080 (bit 7 set). Stock leaves bit 7 alone and so does
  mtk_seninf.c; streaming works with it set.
- NCSI2_INT_STATUS reads 0x1004 while streaming cleanly: bit 2 (ECC no error) and bit 12 (frame
  start), consistent with the 0xFB8 error mask.
- seninf test model: SENINFn_CTRL source 1 + TM_CTL (EN, VSYNC 4, DUMMYPXL 0x28) + TM_SIZE + mux
  source 1 (0x96DF1080) gives no output at all (no VS at CAMSV). Something is missing, a TM clock
  or an enable. It is not needed, since the sensors have test patterns.

---------------------------------------------------------------------------------------------

## 8. Not established

CAMSV path:

1. The IOMMU port of IMGO_SV / IMGO_SV_D on larb2: in no GPL list. Capture works with every larb2
   port claimed. An IOMMU fault report naming the port, with fewer ports claimed, would settle it.
2. The bit order of MediaTek-packed RAW10 output.
3. The meaning of IMGO_SV_CON [23:8] (stock 0x4040 there), of CON2, TG SEN_MODE bit 2, VF_CON bit
   12, the FMT_SEL [27:24] values beyond bit 24, and PATH_CFG bit 12 (the MT8365 driver writes
   0x1000). The stock values are copied.
4. The reset values of most CAMSV registers.
5. The minimum clock set for CAMSV, and whether its TG runs on mm_sel or on the seninf pixel
   clock.
6. Whether SENINF3_CTRL must be programmed when mux 3 takes another port's data. mtk_seninf.c
   writes it for mux 3 and leaves SENINF4_CTRL alone for mux 4, and both muxes deliver frames.
   Mux 3 has not been tried without the write.
7. The grab-window units of the pass-1 TG in two-pixel mode (pixels or pairs). The CAMSV TG counts
   pixels.
8. Whether one unit's reset (SW_CTL) reaches the DMA registers of the other unit, which sit in
   the same page. mtk_camsv.c resets only while no unit runs.

seninf / MCLK:

9. Which of PH_CNT bit 31 (PCEN) and bit 29 actually gates the MCLK pad; the reset values of
   PH_CNT bits 30, 27:7, 5:3 and of SENINF_TOP_CTRL; the meaning of TGCLK_SEL = 1 (the kernel's
   reset value 0x00000001 suggests it is the normal setting). The names PCEN, ADCLK_EN, CLKPOL,
   CLKFL_POL and TGCLK_SEL come from sibling SoCs and are not verified.
10. Register 0x100020F0 (MCLK drive per the library): the block at 0x10002000 is unknown on
    MT8173. Reading it on stock before and after the camera opens would show whether it exists.
11. The MCLK pad pinmux on stock (no kernel code selects CMMCLK/CM2MCLK). The MCLK3 pad (unused).
12. The FIFO_FLUSH_EN / FIFO_PUSH_EN constants (0x3B / 0x3F): magic values.
13. Why the seninf test model gives no output (section 7).

CSI-2 receiver:

14. Every field meaning of the analog blocks (0x10217000 and up) is inferred; there is no public
    header for this PHY.
15. MIPI_RX_CON3C = 0x1541, NCSI2_CTL bit 26, analog 0x20 bit 1 staying set: unknown constants.
16. Whether the hardware offset calibration is required, and whether CSI1 skipping CON38 bit 0 and
    CON3C is intended (the same stock function has the two offset slips of 4.13).
17. The settle factors 400 and 346 (counter clocks per port).
18. The reset value of NCSI2_CTL bit 7 (HSRX_DET_EN).
19. The NCSI2_INT_STATUS bit names (only the 0xFB8 error mask from the deskew code that is never
    called, and the 0x1004 seen while streaming).
20. Board lane wiring and the CSI0/CSI2 ball names. Lane swap and polarity are never configured on
    stock, so the wiring is presumably straight.
21. What 0x1500C000 is on MT8173 (unused).

Pass 1 (fallback, nothing run on hardware):

22. Twin or single raw pipe at 4208 width (the condition in
    NormalPipe_FrmB::_setTgPixelAndDualMode was not traced; TwinDrvImp and dual_cal_platform were
    not traced).
23. EN_P1 bit 0 (TG1_EN), bit 12 (IMGO packer) and bit 10 are named from use only; SEL_GLOBAL bits
    0/1 as double-buffer and 0x6040/0x7040 as set/clear ports are inferred; SEL_GLOBAL bit 14,
    0x4170 = 0xF, 0x40E4/0x40E8 "BYP" and the CQ no-op target 0x4184 are unknown; INT_P1_EN at
    0x4048 is inferred.
24. The IMGO_CON / CON2 constants; the size and purpose of the LSCI dummy buffer; the latch point
    of IMGO_BASE_ADDR; the CQ instruction encoding beyond "offset in [15:0], 0xFC000000 = end".
25. Whether IMGO_FBC = 0 lets the pass-1 DMA write every frame (it does not on CAMSV).

Sensors and board:

26. The S5K3L8 preview binning/scaler arithmetic; the S5K5E8 PLL register semantics (the tables
    can be replayed, new modes cannot be computed). The S5K5E8 24 fps link rate (0x0820 says 836,
    a PLL2 formula gives 800).
27. Whether VGP1 ("only for i2c#3") powers the i2c3 pull-ups or a level shifter; the EEPROM size
    at 0x50 (at least 0xCE3 bytes); the VCM identity at 0x0e (a comment says DW9763).
28. The caller of HalSensor::powerOn/powerOff (the camera device layer) and the time between
    power-on and configure; the SensorList index. Not needed for a driver.
29. Whether any of GIC_SPI 212/213 carries seninf status (no seninf interrupt is used on stock).
