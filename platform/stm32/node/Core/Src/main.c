/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <string.h>

#include "link_stats.h"
#include "boot_counter.h"
#include "low_power.h"
#include "mesh_app.h"
/* Network key: mesh_key.h (not in Git) if present, else the public example. */
#if defined(__has_include)
#if __has_include("mesh_key.h")
#include "mesh_key.h"
#else
#include "mesh_key.example.h"
#endif
#else
#include "mesh_key.example.h"
#endif
#include "replay_store.h"
#include "sx1276.h"
#include "sx1276_port.h"

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* What this firmware does:
 *   APP_MESH 1  mesh node: the same firmware on every board. Each node
 *               broadcasts "msg N" about every 30 s and forwards what it
 *               hears from others (flooding with TTL, duplicates dropped).
 *   APP_MESH 0  radio link test: RADIO_ROLE_TX 1 sends "ping N" every 5 s,
 *               RADIO_ROLE_TX 0 receives and prints PDR / RSSI / SNR. */
#define APP_MESH           1
#define RADIO_ROLE_TX      1
#define NODE_REPORT_MS     60000u  /* mesh: one summary line per minute */
#define MESH_ENCRYPT       1       /* mesh: AES-CCM encrypted messages */
/* A ping takes about 40 ms on air (SF7, BW 125 kHz). Every 5 s that is
 * 0.8 % of the time, under the 1 % duty-cycle limit of the 868.0-868.6 MHz
 * sub-band. Every 2 s it would be 2 %, which is not allowed. */
#define PING_PERIOD_MS     5000u
/* Mesh: own message every 30 s. With 10 s, each node of a two-node test
 * sent its own frame (~70 ms) + the forward of the other's (~70 ms) + a
 * third of a HELLO every 10 s: ~1.5 % of airtime. The 1 % limiter held
 * frames back after ~7 minutes (seen on hardware, 2 Dec 2026). 30 s gives
 * ~0.6 %, room for more neighbors and for forwarding. */
#define OWN_PERIOD_MS      30000u
#define TX_TIMEOUT_MS      1000u   /* SF7, 20 bytes takes about 60 ms */
/* Link test: the receiver also asks the radio every 100 ms whether a
 * packet came in, so it still works if the DIO0 interrupt line is not
 * connected. */
#define RX_POLL_MS         100u
/* Mesh: radio events come from the DIO0 interrupt; the CPU sleeps in
 * between (LOW_POWER_IDLE). The poll is only a slow safety net in case an
 * interrupt is lost, not the main way to get packets. */
#define MESH_RX_POLL_MS    1000u
#define LOW_POWER_IDLE     1       /* mesh: sleep (WFI) when there is nothing to do */
/* Replay table checkpoints: checked once a second, written to flash only
 * when a sender moved REPLAY_SAVE_STEP counters (see replay_store.h). */
#define REPLAY_SAVE_CHECK_MS 1000u
/* Link statistics on the receiver: one "STATS" line after this many pings
 * (20 pings = about 100 s), and a noise floor reading every second. */
#define STATS_WINDOW       20u
#define NOISE_SAMPLE_MS    1000u

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
SPI_HandleTypeDef hspi1;

UART_HandleTypeDef huart1;

/* USER CODE BEGIN PV */
static sx1276_t radio;
static int radio_status = SX1276_ERR_ARGS;
static uint8_t  tx_busy;           /* waiting for TxDone */
static uint32_t tx_started_ms;
#if APP_MESH
static mesh_app_t app;             /* mesh node state (core/mesh_app.c) */
#else
static link_stats_t stats;         /* receiver: PDR, losses, RSSI/SNR, noise */
#if RADIO_ROLE_TX
static uint32_t last_ping_ms;
static uint32_t ping_counter;
#endif
#endif

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_SPI1_Init(void);
static void MX_USART1_UART_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/* Sends a text line to USART1 (PA9, 115200 8N1) for a USB-UART adapter. */
static void log_line(const char *text)
{
  HAL_UART_Transmit(&huart1, (uint8_t *)text, (uint16_t)strlen(text), 100);
}

/* PC13 LED is active low. */
static void led(int on)
{
  HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, on ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static void led_flashes(unsigned count, uint32_t on_ms, uint32_t off_ms)
{
  for (unsigned i = 0; i < count; i++) {
    led(1);
    HAL_Delay(on_ms);
    led(0);
    HAL_Delay(off_ms);
  }
}

/* Radio did not start. The number of flashes tells what was read from
 * RegVersion, so wiring problems can be found without a UART adapter:
 *   2 flashes: 0x00  (no power, MISO stuck low, NSS/SCK not reaching the chip)
 *   3 flashes: 0xFF  (MISO not connected / floating, chip held in reset)
 *   4 flashes: version read but other error (unstable contact, SPI error) */
static void show_radio_error(void)
{
  unsigned flashes = 4;
  if (radio_status == SX1276_ERR_VERSION && radio.version == 0x00) {
    flashes = 2;
  } else if (radio_status == SX1276_ERR_VERSION && radio.version == 0xFF) {
    flashes = 3;
  }
  led_flashes(flashes, 200, 300);
  HAL_Delay(1500);
}

#if !APP_MESH
/* Reads one radio event (after DIO0) and logs it. */
static void handle_radio_event(void)
{
  /* static: the stack is only 1 KB (CubeMX default), keep big buffers off it. */
  static char line[160];
  static uint8_t data[255];
  sx1276_event_t ev = SX1276_EVENT_NONE;

  if (sx1276_handle_dio0(&radio, &ev) != SX1276_OK) {
    log_line("DIO0: SPI error\r\n");
    return;
  }

  switch (ev) {
  case SX1276_EVENT_TX_DONE:
    if (!tx_busy) {
      break;                       /* no packet was being sent: ignore */
    }
    tx_busy = 0;
    HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
    snprintf(line, sizeof(line), "TX done in %lu ms\r\n",
             (unsigned long)(HAL_GetTick() - tx_started_ms));
    log_line(line);
    break;

  case SX1276_EVENT_RX_DONE: {
    sx1276_rx_info_t info;
    if (sx1276_read_packet(&radio, data, sizeof(data), &info) == SX1276_OK) {
      HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
      snprintf(line, sizeof(line), "RX %u B, RSSI %d dBm, SNR %d dB: %.*s\r\n",
               (unsigned)info.len, (int)info.rssi_dbm, (int)info.snr_db,
               (int)info.len, (const char *)data);
      log_line(line);

      uint32_t seq;
      if (link_stats_parse_ping(data, info.len, &seq)) {
        link_stats_on_packet(&stats, seq, info.rssi_dbm, info.snr_db);
        if (link_stats_expected(&stats) >= STATS_WINDOW) {
          int n = link_stats_format(&stats, line, sizeof(line) - 2u);
          if (n > 0) {
            log_line("STATS ");
            log_line(line);
            log_line("\r\n");
          }
          link_stats_reset(&stats);
        }
      }
    }
    break;
  }

  case SX1276_EVENT_RX_CRC_ERROR:
    link_stats_on_crc_error(&stats);
    log_line("RX: CRC error, packet dropped\r\n");
    break;

  default:
    break;
  }
}
#endif /* !APP_MESH */

#if APP_MESH
static const char *drop_reason_text(const mesh_app_rx_t *rx)
{
  switch (rx->app_reason) {
  case MESH_APP_DROP_AUTH:      return "bad tag (forged or other key)";
  case MESH_APP_DROP_REPLAY:    return "replayed";
  case MESH_APP_DROP_PLAINTEXT: return "unencrypted";
  default:                      break;
  }
  switch (rx->reason) {
  case MESH_DROP_OWN:         return "own echo";
  case MESH_DROP_DUPLICATE:   return "duplicate";
  case MESH_DROP_TTL_EXPIRED: return "TTL expired";
  default:                    return "invalid";
  }
}

/* A seed that differs between boards and between boots: the chip's unique
 * ID, the timer, and the low bits of the radio noise (RSSI), which are
 * random. Used for the first msg_id, the backoff and the jitter. */
static uint32_t make_seed(void)
{
  uint32_t seed = HAL_GetUIDw0() ^ (HAL_GetUIDw1() << 7) ^ (HAL_GetUIDw2() << 13) ^ HAL_GetTick();
  for (int i = 0; i < 32; i++) {
    int16_t rssi = 0;
    sx1276_read_rssi_dbm(&radio, &rssi);
    seed = (seed << 1) ^ (seed >> 31) ^ ((uint32_t)rssi & 1u);
    HAL_Delay(1);
  }
  return seed;
}

/* Handles one radio event: a received frame goes to the mesh logic,
 * TxDone puts the radio back into receive mode. */
static void mesh_radio_event(void)
{
  static char line[160];
  static uint8_t data[255];
  sx1276_event_t ev = SX1276_EVENT_NONE;

  if (sx1276_handle_dio0(&radio, &ev) != SX1276_OK) {
    log_line("DIO0: SPI error\r\n");
    return;
  }

  if (ev == SX1276_EVENT_TX_DONE) {
    if (tx_busy) {
      tx_busy = 0;
      sx1276_start_rx(&radio);     /* half duplex: listen again */
    }
    return;
  }
  if (ev == SX1276_EVENT_RX_CRC_ERROR) {
    log_line("RX: LoRa CRC error\r\n");
    return;
  }
  if (ev != SX1276_EVENT_RX_DONE) {
    return;
  }

  sx1276_rx_info_t info;
  if (sx1276_read_packet(&radio, data, sizeof(data), &info) != SX1276_OK) {
    return;
  }
  static mesh_app_rx_t rx;         /* ~300 bytes: keep it off the 1 KB stack */
  mesh_app_on_frame(&app, data, info.len, info.rssi_dbm, info.snr_db, HAL_GetTick(), &rx);

  if (rx.result == MESH_APP_RX_DROPPED && rx.pkt.type == MESH_TYPE_HELLO &&
      rx.reason == MESH_DROP_OWN) {
    snprintf(line, sizeof(line), "ADDRESS CONFLICT: HELLO #%u from another node with our address %04X\r\n",
             (unsigned)rx.pkt.msg_id, (unsigned)rx.pkt.src);
  } else if (rx.result == MESH_APP_RX_HANDLED && rx.hello) {
    snprintf(line, sizeof(line), "RX HELLO from %04X #%u, RSSI %d SNR %d%s\r\n",
             (unsigned)rx.pkt.src, (unsigned)rx.pkt.msg_id, (int)info.rssi_dbm,
             (int)info.snr_db, rx.neighbor == NEIGHBOR_NEW ? ": new neighbor" : "");
  } else if (rx.result == MESH_APP_RX_INVALID) {
    snprintf(line, sizeof(line), "RX %u B: not a mesh frame (error %d), RSSI %d\r\n",
             (unsigned)info.len, rx.parse_status, (int)info.rssi_dbm);
  } else if (rx.result == MESH_APP_RX_DROPPED) {
    snprintf(line, sizeof(line), "DROP %s: from %04X #%u ttl %u, RSSI %d\r\n",
             drop_reason_text(&rx), (unsigned)rx.pkt.src,
             (unsigned)rx.pkt.msg_id, (unsigned)rx.pkt.ttl, (int)info.rssi_dbm);
  } else {
    HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
    const char *what = (rx.actions & MESH_ACTION_DELIVER)
                           ? (rx.queued ? "DELIVER+FWD" : "DELIVER")
                           : "FWD";
    snprintf(line, sizeof(line), "RX %s%s: from %04X #%u ttl %u, RSSI %d SNR %d: %.*s\r\n",
             what, rx.secure ? " [enc]" : "", (unsigned)rx.pkt.src, (unsigned)rx.pkt.msg_id,
             (unsigned)rx.pkt.ttl, (int)info.rssi_dbm, (int)info.snr_db,
             (rx.actions & MESH_ACTION_DELIVER) ? (int)rx.text_len : 0, (const char *)rx.text);
  }
  log_line(line);
}

/* Starts the next transmission if the mesh logic has one due. */
/* Called when the radio did not behave (no TxDone, SPI error). Reads
 * RegOpMode to tell why, and configures the module again if it lost its
 * LoRa settings:
 *   0x00 or 0xFF  no SPI answer (contact, power of the module)
 *   bit 7 = 0     module was reset (e.g. supply dip): back in FSK mode
 *   0x81 / 0x85   LoRa standby / RX: TxDone was sent but not seen (DIO0)
 * The re-init takes about 20 ms with blocking delays; it only runs after
 * a failure, never in normal operation. */
static void radio_check(const char *what)
{
  static char line[96];
  static uint32_t reinits;
  uint8_t op = 0;
  int rc = sx1276_read_reg(&radio, SX1276_REG_OP_MODE, &op);
  int lost = (rc != SX1276_OK) || op == 0x00u || op == 0xFFu ||
             (op & SX1276_MODE_LONG_RANGE) == 0u;

  snprintf(line, sizeof(line), "%s (RegOpMode 0x%02X)%s\r\n", what, (unsigned)op,
           lost ? ": module lost its settings" : "");
  log_line(line);

  if (lost) {
    sx1276_config_t cfg = sx1276_default_config();
    int st = sx1276_init(&radio, sx1276_port_hal(), &cfg);
    reinits++;
    snprintf(line, sizeof(line), "Radio re-init #%lu: status %d, RegVersion 0x%02X\r\n",
             (unsigned long)reinits, st, (unsigned)radio.version);
    log_line(line);
  }
  sx1276_start_rx(&radio);
}

static void mesh_try_send(uint32_t now)
{
  static uint8_t frame[MESH_MAX_FRAME_SIZE];
  static char line[120];
  uint8_t len = 0;
  mesh_app_tx_kind_t kind;

  if (tx_busy || !mesh_app_poll(&app, now, frame, &len, &kind)) {
    return;
  }
  if (sx1276_send(&radio, frame, len) != SX1276_OK) {
    mesh_app_tx_failed(&app);      /* keep the "sent" counts honest */
    radio_check("TX: send failed");
    return;
  }
  tx_busy = 1;
  tx_started_ms = now;

  static mesh_packet_t pkt;
  if (mesh_packet_parse(frame, len, &pkt) == MESH_OK) {
    if (kind == MESH_APP_TX_OWN && pkt.type == MESH_TYPE_SECURE_DATA) {
      snprintf(line, sizeof(line), "TX own #%u ttl %u [enc, %u B on air]: msg %lu\r\n",
               (unsigned)pkt.msg_id, (unsigned)pkt.ttl, (unsigned)len,
               (unsigned long)(app.own_counter - 1u));
    } else if (kind == MESH_APP_TX_OWN) {
      snprintf(line, sizeof(line), "TX own #%u ttl %u: %.*s\r\n",
               (unsigned)pkt.msg_id, (unsigned)pkt.ttl, (int)pkt.len, (const char *)pkt.payload);
    } else if (kind == MESH_APP_TX_HELLO) {
      snprintf(line, sizeof(line), "TX HELLO #%u\r\n", (unsigned)pkt.msg_id);
    } else {
      snprintf(line, sizeof(line), "TX fwd: from %04X #%u ttl %u\r\n",
               (unsigned)pkt.src, (unsigned)pkt.msg_id, (unsigned)pkt.ttl);
    }
    log_line(line);
  }
}

static void mesh_report(void)
{
  static char line[256];
  const mesh_app_counters_t *c = &app.cnt;
  snprintf(line, sizeof(line),
           "NODE %04X: sent %lu, fwd %lu, rx %lu, delivered %lu, dup %lu, "
           "own echo %lu, ttl %lu, bad %lu, queue full %lu, duty waits %lu, "
           "auth %lu, replay %lu, plain %lu\r\n",
           (unsigned)app.node.addr, (unsigned long)c->own_sent, (unsigned long)c->forwarded,
           (unsigned long)c->rx_frames, (unsigned long)c->delivered,
           (unsigned long)c->dropped_dup, (unsigned long)c->dropped_own,
           (unsigned long)c->dropped_ttl, (unsigned long)c->rx_invalid,
           (unsigned long)c->queue_full, (unsigned long)c->duty_waits,
           (unsigned long)c->dropped_auth, (unsigned long)c->dropped_replay,
           (unsigned long)c->dropped_plain);
  log_line(line);
  snprintf(line, sizeof(line),
           "ERRORS: tx failed %lu, own skipped %lu, address conflicts %lu, neighbor table full %lu\r\n",
           (unsigned long)c->tx_failed, (unsigned long)c->seal_failed,
           (unsigned long)c->addr_conflicts, (unsigned long)c->neighbors_full);
  log_line(line);
#if LOW_POWER_IDLE
  uint32_t busy = low_power_busy_permille();
  snprintf(line, sizeof(line), "CPU busy %lu.%lu %% (asleep the rest)\r\n",
           (unsigned long)(busy / 10u), (unsigned long)(busy % 10u));
  log_line(line);
#endif

  /* Neighbor table: who this node hears directly, from their HELLOs. */
  uint32_t now = HAL_GetTick();
  snprintf(line, sizeof(line), "NEIGHBORS %lu (hello sent %lu, rx %lu, lost %lu)\r\n",
           (unsigned long)neighbor_count(&app.neighbors), (unsigned long)c->hello_sent,
           (unsigned long)c->hello_rx, (unsigned long)c->neighbors_lost);
  log_line(line);
  for (uint32_t i = 0; i < NEIGHBOR_MAX; i++) {
    const neighbor_t *n = neighbor_at(&app.neighbors, i);
    if (n == NULL) {
      continue;
    }
    snprintf(line, sizeof(line), "  %04X: RSSI %d SNR %d, link %u%% (%lu heard, %lu missed), %lu s ago\r\n",
             (unsigned)n->addr, (int)n->rssi_dbm, (int)n->snr_db,
             (unsigned)neighbor_link_percent(n), (unsigned long)n->heard,
             (unsigned long)n->missed, (unsigned long)((now - n->last_seen_ms) / 1000u));
    log_line(line);
  }
}

#if MESH_ENCRYPT
/* Gives the node a fresh range of 65536 encryption counters, based on the
 * boot counter in flash: boot N uses N << 16 .. (N << 16) | 0xFFFF. A
 * nonce is therefore never reused, even after a reset. */
static int mesh_use_counter_range(int rc, uint32_t boot)
{
  static char line[96];
  if (rc != BOOT_COUNTER_OK) {
    snprintf(line, sizeof(line), "Boot counter error %d: no encryption, own messages stopped\r\n", rc);
    log_line(line);
    return 0;
  }
  if (boot > 0xFFFFu) {
    log_line("Counter space used up: change the network key; own messages stopped\r\n");
    return 0;
  }
  uint32_t first = boot << 16;
  if (!app.secure_on) {
    static const uint8_t key[] = MESH_NETWORK_KEY;
    /* An old 16-byte (AES-128) key must not be zero-padded silently. */
    _Static_assert(sizeof(key) == SECURE_KEY_SIZE, "MESH_NETWORK_KEY must be 32 bytes (AES-256)");
    mesh_app_enable_security(&app, key, first, first | 0xFFFFu);
  } else {
    mesh_app_set_counter_range(&app, first, first | 0xFFFFu);
  }
  snprintf(line, sizeof(line), "Encryption on, boot %lu, counters %08lX..%08lX%s\r\n",
           (unsigned long)boot, (unsigned long)first, (unsigned long)(first | 0xFFFFu),
#ifdef MESH_KEY_IS_EXAMPLE
           " (EXAMPLE KEY)"
#else
           ""
#endif
  );
  log_line(line);
  return 1;
}

static int mesh_new_counter_range(void)
{
  uint32_t boot = 0;
  int rc = boot_counter_next(&boot);
  return mesh_use_counter_range(rc, boot);
}
#endif

/* One pass of the mesh main loop. */
static void mesh_loop(void)
{
  static uint32_t last_poll_ms;
  static uint32_t last_report_ms;
  uint32_t now = HAL_GetTick();

  /* Radio events: the DIO0 interrupt flag (or, rarely, the safety poll). */
  if (sx1276_port_dio0_pending() || now - last_poll_ms >= MESH_RX_POLL_MS) {
    last_poll_ms = now;
    mesh_radio_event();
  }
  if (tx_busy && now - tx_started_ms > TX_TIMEOUT_MS) {
    tx_busy = 0;                   /* TxDone missed: do not get stuck */
    radio_check("TX timeout");
  }
#if MESH_ENCRYPT
  /* A new range every 65536 own messages (~3 weeks at one per 30 s). If
   * that fails, do not try again on every pass: each try writes to flash
   * and would wear it out within minutes. The node then stays silent
   * (fail closed) until the next reset. */
  static uint8_t counter_refill_failed;
  if (app.secure_on && !counter_refill_failed && mesh_app_counters_left(&app) == 0u) {
    if (!mesh_new_counter_range()) {
      counter_refill_failed = 1;
    }
  }
  static uint32_t last_replay_save_ms;
  static uint8_t  replay_store_ok = 1;
  if (app.secure_on && replay_store_ok && now - last_replay_save_ms >= REPLAY_SAVE_CHECK_MS) {
    last_replay_save_ms = now;
    if (replay_store_save_due(&app.replay) != REPLAY_STORE_OK) {
      replay_store_ok = 0;         /* report once, then keep running from RAM */
      log_line("Replay checkpoint write failed: table kept in RAM only\r\n");
    }
  }
#endif
  mesh_try_send(now);

  if (now - last_report_ms >= NODE_REPORT_MS) {
    last_report_ms = now;
    mesh_report();
  }
}
#endif /* APP_MESH */

/* Prints why the MCU started, then clears the flags so that the next reset
 * shows its own cause. On STM32F1 every reset also pulls NRST low, so:
 *   POWER (+PIN)  supply was off or dropped below ~1.9 V (power-on/down)
 *   PIN only      external reset: RESET button, ST-Link RST wire or noise
 *                 on the NRST line
 *   IWDG / WWDG   a watchdog fired; SOFTWARE: NVIC_SystemReset() */
static void log_reset_cause(void)
{
  char line[96];
  snprintf(line, sizeof(line), "Reset cause:%s%s%s%s%s%s\r\n",
           __HAL_RCC_GET_FLAG(RCC_FLAG_PORRST)  ? " POWER" : "",
           __HAL_RCC_GET_FLAG(RCC_FLAG_PINRST)  ? " PIN" : "",
           __HAL_RCC_GET_FLAG(RCC_FLAG_SFTRST)  ? " SOFTWARE" : "",
           __HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST) ? " IWDG" : "",
           __HAL_RCC_GET_FLAG(RCC_FLAG_WWDGRST) ? " WWDG" : "",
           __HAL_RCC_GET_FLAG(RCC_FLAG_LPWRRST) ? " LOW-POWER" : "");
  log_line(line);
  __HAL_RCC_CLEAR_RESET_FLAGS();
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_SPI1_Init();
  MX_USART1_UART_Init();
  /* USER CODE BEGIN 2 */
  log_reset_cause();
#if APP_MESH && LOW_POWER_IDLE
  low_power_init();
#endif
  /* Reset the SX1276, check RegVersion == 0x12 and configure LoRa
   * (868.1 MHz, SF7, 10 dBm). */
  sx1276_config_t radio_cfg = sx1276_default_config();
  radio_status = sx1276_init(&radio, sx1276_port_hal(), &radio_cfg);

  char msg[64];
  snprintf(msg, sizeof(msg), "SX1276 init: status %d, RegVersion 0x%02X\r\n",
           radio_status, (unsigned)radio.version);
  log_line(msg);

  if (radio_status == SX1276_OK) {
    led_flashes(3, 80, 80);        /* radio found */
#if APP_MESH
    sx1276_start_rx(&radio);
    mesh_app_config_t mesh_cfg = mesh_app_default_config();
    mesh_cfg.period_ms = OWN_PERIOD_MS;
    /* The duty-cycle limiter must count airtime with the settings the
     * radio really uses: with SF10 a frame is ~8x longer than with SF7.
     * BW 125 kHz and CR 4/5 are fixed in the driver (and in the defaults). */
    mesh_cfg.radio.sf = radio_cfg.spreading_factor;
    mesh_cfg.radio.preamble = radio_cfg.preamble_len;
    uint16_t addr = mesh_app_addr_from_uid(HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2());
    /* The boot counter makes the seed differ after every reset. Radio noise
     * alone read the same each time on the boards: the first msg_id (and
     * HELLO number) repeated, and neighbors dropped new messages as
     * duplicates of old ones. */
    uint32_t boot = 0;
    int boot_rc = boot_counter_next(&boot);
    mesh_app_init(&app, addr, make_seed() ^ (boot * 0x9E3779B1u), &mesh_cfg, HAL_GetTick());
    snprintf(msg, sizeof(msg), "Mesh node %04X, first msg_id %u\r\n",
             (unsigned)addr, (unsigned)app.node.next_msg_id);
    log_line(msg);
#if MESH_ENCRYPT
    /* Fail closed: if encryption cannot be switched on below, the node
     * sends no plaintext instead of falling back to it. */
    mesh_app_require_security(&app);
    mesh_app_set_node_id(&app, secure_node_id_from_uid(HAL_GetUIDw0(), HAL_GetUIDw1(),
                                                       HAL_GetUIDw2()));
    if (mesh_use_counter_range(boot_rc, boot)) {
      /* Replay table from flash: frames recorded before this reset are
       * still rejected (see replay_store.h). */
      uint32_t loaded = 0;
      int rs = replay_store_load(&app.replay, &loaded);
      snprintf(msg, sizeof(msg), "Replay table: %lu sender(s) from flash, status %d\r\n",
               (unsigned long)loaded, rs);
      log_line(msg);
    }
#else
    (void)boot_rc;
#endif
#elif RADIO_ROLE_TX
    log_line("Role: transmitter\r\n");
#else
    log_line("Role: receiver\r\n");
    if (sx1276_start_rx(&radio) != SX1276_OK) {
      log_line("start RX failed\r\n");
    }
#endif
  }

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    if (radio_status != SX1276_OK) {
      show_radio_error();
      continue;
    }

#if APP_MESH
    mesh_loop();
#if LOW_POWER_IDLE
    low_power_idle();
#endif
#else
    /* Events from the radio: the interrupt only set a flag. */
    if (sx1276_port_dio0_pending()) {
      handle_radio_event();
    }
#if !RADIO_ROLE_TX
    else {
      static uint32_t last_poll_ms;
      if (HAL_GetTick() - last_poll_ms >= RX_POLL_MS) {
        last_poll_ms = HAL_GetTick();
        handle_radio_event();      /* reads RegIrqFlags; no flag = nothing to do */
      }
      /* Noise floor: RSSI while no packet is on air. Under interference
       * it rises from about -120 dBm. */
      static uint32_t last_noise_ms;
      if (HAL_GetTick() - last_noise_ms >= NOISE_SAMPLE_MS) {
        last_noise_ms = HAL_GetTick();
        int16_t noise_dbm;
        if (sx1276_read_rssi_dbm(&radio, &noise_dbm) == SX1276_OK) {
          link_stats_on_noise(&stats, noise_dbm);
        }
      }
    }
#endif

#if RADIO_ROLE_TX
    uint32_t now = HAL_GetTick();
    if (tx_busy && now - tx_started_ms > TX_TIMEOUT_MS) {
      tx_busy = 0;                 /* TxDone was missed: do not get stuck */
      log_line("TX timeout\r\n");
    }
    if (!tx_busy && now - last_ping_ms >= PING_PERIOD_MS) {
      char ping[24];
      int n = snprintf(ping, sizeof(ping), "ping %lu", (unsigned long)ping_counter++);
      if (sx1276_send(&radio, (const uint8_t *)ping, (uint8_t)n) == SX1276_OK) {
        tx_busy = 1;
        tx_started_ms = now;
      } else {
        log_line("send failed\r\n");
      }
      last_ping_ms = now;
    }
#endif
#endif /* APP_MESH */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief SPI1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI1_Init(void)
{

  /* USER CODE BEGIN SPI1_Init 0 */

  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */

  /* USER CODE END SPI1_Init 1 */
  /* SPI1 parameter configuration*/
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 10;
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI1_Init 2 */

  /* USER CODE END SPI1_Init 2 */

}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(RADIO_NSS_GPIO_Port, RADIO_NSS_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(RADIO_RESET_GPIO_Port, RADIO_RESET_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin : LED_Pin */
  GPIO_InitStruct.Pin = LED_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : RADIO_NSS_Pin */
  GPIO_InitStruct.Pin = RADIO_NSS_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(RADIO_NSS_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : RADIO_RESET_Pin */
  GPIO_InitStruct.Pin = RADIO_RESET_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(RADIO_RESET_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : RADIO_DIO0_Pin */
  GPIO_InitStruct.Pin = RADIO_DIO0_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_PULLDOWN;
  HAL_GPIO_Init(RADIO_DIO0_GPIO_Port, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(RADIO_DIO0_EXTI_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(RADIO_DIO0_EXTI_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/* Called by the HAL from EXTI1_IRQHandler when DIO0 (PB1) goes high.
 * Runs in interrupt context: only record the event, no SPI here. */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == RADIO_DIO0_Pin) {
    sx1276_port_dio0_isr();
  }
}

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
