// HdmiSync: receives the sync box ESP32's picture frames over SPI (BK7231N as slave)
// and maps them to the LED strip. Frames: HS_FRAME_BYTES (16 x 16 RGB) per CS-low burst.
//
// The SDK's (armino) SPI driver configures the port as slave; RX then runs on GDMA in repeat
// mode into a ring larger than one frame, the way the stock firmware's SDK calls did it.
// The driver's "slave release" (CS up) interrupt marks the end of each burst: the bytes the
// DMA wrote since the previous CS-up form a frame if there are exactly HS_FRAME_BYTES of them.
#include "../new_common.h"
#include "../new_pins.h"
#include "../new_cfg.h"
#include "../cmnds/cmd_public.h"
#include "../logging/logging.h"

#if ENABLE_DRIVER_HDMISYNC

#include <include.h>
#include <arm_arch.h>
#include "general_dma_pub.h"
#include "drv_model_pub.h"
#include "rtos_pub.h"
#include "../../beken378/func/user_driver/armino/spi/spi.h"
#include "drv_local.h"
#include "hdmisync_map.h"

// BK7231N SPI registers (beken378/driver/spi/spi.h, which clashes with the armino spi.h)
#define SPI_CTRL          (0x00802700 + 0 * 4)
#define SPI_CONFIG        (0x00802700 + 1 * 4)
#define SPI_DAT           (0x00802700 + 3 * 4)
#define TXOVR_EN          (1UL << 4)
#define RXOVR_EN          (1UL << 5)
#define TXINT_EN          (1UL << 6)
#define RXINT_EN          (1UL << 7)
#define SPI_TX_EN         (1UL << 0)
#define SPI_RX_EN         (1UL << 1)
#define SPI_TX_FINISH_EN  (1UL << 2)
#define SPI_RX_FINISH_EN  (1UL << 3)

#define HS_RING 1024                      // > frame, so a burst length is unambiguous modulo the ring
#define HS_RX_DMA_CHANNEL GDMA_CHANNEL_1  // what the SDK's spi_slave_bk7231n.c uses for slave RX
// stock firmware: "spi slave dma init: mode:1" = CPOL 0, CPHA 1 (SPI_MODE_1 in spi_pub.h)
#define HS_POLARITY SPI_POLARITY_LOW
#define HS_PHASE SPI_PHASE_2ND_EDGE

static uint8_t g_ring[HS_RING] __attribute__((aligned(4)));
static uint8_t g_frame[HS_FRAME_BYTES];
static volatile uint32_t g_frameTime;
static volatile int g_haveFrame;
static volatile uint32_t g_ok, g_dropped, g_lastDropLen, g_csUps;
static volatile int g_burstStart;
static uint32_t g_okPrevSec, g_fps;
static int g_running;

static int HdmiSync_RingPos(void) {
	GDMA_CFG_ST c;
	c.channel = HS_RX_DMA_CHANNEL;
	c.param = 0;
	uint32_t remain = sddev_control(GDMA_DEV_NAME, CMD_GDMA_GET_REMAIN_LENGTH, &c);
	return (int)((HS_RING - remain % HS_RING) % HS_RING);
}

static void HdmiSync_SetBits(uint32_t reg, uint32_t bits, int on) {
	uint32_t v = REG_READ(reg);
	REG_WRITE(reg, on ? (v | bits) : (v & ~bits));
}

// SPI interrupt context: called by the SDK driver on every CS rising edge (slave mode)
static void HdmiSync_OnCsUp(spi_id_t id, void *param) {
	int pos = HdmiSync_RingPos();
	int len = (pos - g_burstStart + HS_RING) % HS_RING;
	g_csUps++;
	if (len == HS_FRAME_BYTES) {
		int first = HS_RING - g_burstStart;
		if (first >= HS_FRAME_BYTES) {
			memcpy(g_frame, g_ring + g_burstStart, HS_FRAME_BYTES);
		} else {
			memcpy(g_frame, g_ring + g_burstStart, first);
			memcpy(g_frame + first, g_ring, HS_FRAME_BYTES - first);
		}
		g_frameTime = rtos_get_time();
		g_haveFrame = 1;
		g_ok++;
	} else {
		g_dropped++;
		g_lastDropLen = len;
	}
	g_burstStart = pos;
}

static int HdmiSync_StartRx(void) {
	spi_config_t cfg = { 0 };
	cfg.role = SPI_ROLE_SLAVE;
	cfg.bit_width = SPI_BIT_WIDTH_8BITS;
	cfg.polarity = HS_POLARITY;
	cfg.phase = HS_PHASE;
	cfg.wire_mode = SPI_4WIRE_MODE;   // 4-wire: CS-up interrupt enabled by the driver
	cfg.baud_rate = 1000000;          // ESP32 master clocks at 1 MHz; slave follows SCK anyway
	cfg.bit_order = SPI_MSB_FIRST;
	if (bk_spi_driver_init() != BK_OK || bk_spi_init(SPI_ID_0, &cfg) != BK_OK) {
		return -1;
	}
	// The DMA reads the FIFO: keep the driver's FIFO/finish/overflow handling out of the way,
	// leave only the CS-up interrupt (what the SDK's own slave DMA setup disables, minus CS)
	HdmiSync_SetBits(SPI_CTRL, TXINT_EN | RXINT_EN | TXOVR_EN | RXOVR_EN, 0);
	HdmiSync_SetBits(SPI_CONFIG, SPI_TX_FINISH_EN | SPI_RX_FINISH_EN | SPI_TX_EN, 0);
	bk_spi_register_tx_finish_isr(SPI_ID_0, HdmiSync_OnCsUp, NULL);

	GDMACFG_TPYES_ST init;
	GDMA_CFG_ST en;
	os_memset(&init, 0, sizeof(init));
	init.dstdat_width = 32;           // as the SDK: DTCM is written in words
	init.srcdat_width = 8;
	init.dstptr_incr = 1;
	init.srcptr_incr = 0;
	init.src_start_addr = (void *)SPI_DAT;
	init.dst_start_addr = g_ring;
	init.channel = HS_RX_DMA_CHANNEL;
	init.prio = 0;
	init.u.type5.dst_loop_start_addr = g_ring;
	init.u.type5.dst_loop_end_addr = g_ring + HS_RING;
	init.src_module = GDMA_X_SRC_GSPI_RX_REQ;
	init.dst_module = GDMA_X_DST_DTCM_WR_REQ;
	sddev_control(GDMA_DEV_NAME, CMD_GDMA_CFG_TYPE5, &init);
	en.channel = HS_RX_DMA_CHANNEL;
	en.param = HS_RING;
	sddev_control(GDMA_DEV_NAME, CMD_GDMA_SET_TRANS_LENGTH, &en);
	en.param = 1;                     // repeat
	sddev_control(GDMA_DEV_NAME, CMD_GDMA_CFG_WORK_MODE, &en);

	g_burstStart = 0;
	en.param = 1;
	sddev_control(GDMA_DEV_NAME, CMD_GDMA_SET_DMA_ENABLE, &en);
	HdmiSync_SetBits(SPI_CONFIG, SPI_RX_EN, 1);
	g_burstStart = HdmiSync_RingPos();
	return 0;
}

static void HdmiSync_StopRx(void) {
	GDMA_CFG_ST en;
	HdmiSync_SetBits(SPI_CONFIG, SPI_RX_EN, 0);
	en.channel = HS_RX_DMA_CHANNEL;
	en.param = 0;
	sddev_control(GDMA_DEV_NAME, CMD_GDMA_SET_DMA_ENABLE, &en);
	bk_spi_unregister_tx_finish_isr(SPI_ID_0);
	bk_spi_deinit(SPI_ID_0);
}

// Copies the newest complete frame; false if none has arrived yet.
bool HdmiSync_GetFrame(uint8_t *dst, uint32_t *age_ms) {
	if (!g_haveFrame) {
		return false;
	}
	GLOBAL_INT_DECLARATION();
	GLOBAL_INT_DISABLE();
	memcpy(dst, g_frame, HS_FRAME_BYTES);
	uint32_t t = g_frameTime;
	GLOBAL_INT_RESTORE();
	if (age_ms) {
		*age_ms = rtos_get_time() - t;
	}
	return true;
}

static commandResult_t HdmiSync_CMD_Stats(const void *context, const char *cmd, const char *args, int flags) {
	ADDLOG_INFO(LOG_FEATURE_DRV, "HdmiSync: frames ok %u, dropped %u (last dropped length %u), CS-ups %u, %u fps, ring pos %i",
		g_ok, g_dropped, g_lastDropLen, g_csUps, g_fps, HdmiSync_RingPos());
	return CMD_RES_OK;
}

// 16 lines, each 16 cells as RRGGBB in received byte order (no format applied)
static commandResult_t HdmiSync_CMD_Dump(const void *context, const char *cmd, const char *args, int flags) {
	static uint8_t f[HS_FRAME_BYTES];
	char line[HS_GRID * 7 + 1];
	uint32_t age;
	if (!HdmiSync_GetFrame(f, &age)) {
		ADDLOG_INFO(LOG_FEATURE_DRV, "HdmiSync: no frame received yet");
		return CMD_RES_OK;
	}
	ADDLOG_INFO(LOG_FEATURE_DRV, "HdmiSync: frame age %u ms", age);
	for (int r = 0; r < HS_GRID; r++) {
		char *p = line;
		for (int c = 0; c < HS_GRID; c++) {
			const uint8_t *px = f + (r * HS_GRID + c) * 3;
			p += sprintf(p, "%02X%02X%02X ", px[0], px[1], px[2]);
		}
		ADDLOG_INFO(LOG_FEATURE_DRV, "%02i: %s", r, line);
	}
	return CMD_RES_OK;
}

void HdmiSync_OnEverySecond(void) {
	uint32_t ok = g_ok;
	g_fps = ok - g_okPrevSec;
	g_okPrevSec = ok;
}

void HdmiSync_Init(void) {
	if (HdmiSync_StartRx() != 0) {
		ADDLOG_ERROR(LOG_FEATURE_DRV, "HdmiSync: SPI slave init failed");
		return;
	}
	g_running = 1;
	CMD_RegisterCommand("HdmiSync_Stats", HdmiSync_CMD_Stats, NULL);
	CMD_RegisterCommand("HdmiSync_Dump", HdmiSync_CMD_Dump, NULL);
	ADDLOG_INFO(LOG_FEATURE_DRV, "HdmiSync: receiving %i-byte frames", HS_FRAME_BYTES);
}

void HdmiSync_Shutdown(void) {
	if (g_running) {
		HdmiSync_StopRx();
		g_running = 0;
	}
}

#endif // ENABLE_DRIVER_HDMISYNC
