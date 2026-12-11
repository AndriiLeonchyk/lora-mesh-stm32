# Pinout

Single reference for every connection of one node (Blue Pill STM32F103C8T6 + RFM95W). Pins are configured in `platform/stm32/node/node.ioc`; do not change them without updating this file. Wiring tips and the bring-up log are in [`hardware.md`](hardware.md).

## RFM95W (SX1276) over SPI1

| RFM95W | Blue Pill | Direction | Note |
|---|---|---|---|
| 3.3V | 3.3V | power | **3.3 V only**, never 5 V. Put 10 µF + 100 nF to GND right at the module |
| GND | GND | power | |
| SCK | PA5 | MCU → radio | SPI1 SCK, mode 0, 4.5 Mbit/s |
| MISO | PA6 | radio → MCU | SPI1 MISO. A bad contact reads `RegVersion 0xFF` |
| MOSI | PA7 | MCU → radio | SPI1 MOSI |
| NSS | PA4 | MCU → radio | Chip select, software GPIO, high when idle |
| RESET | PB0 | MCU → radio | High = running; pulsed low at start |
| DIO0 | PB1 | radio → MCU | EXTI1, rising edge, pull-down: TxDone / RxDone (also polled every 100 ms) |
| ANT | antenna | | 868 MHz antenna, ~8.2 cm wire for bench tests. **Never transmit without it** |

## Debug and programming

| Function | Blue Pill | Connects to | Note |
|---|---|---|---|
| SWDIO | DIO (PA13) | ST-Link SWDIO | |
| SWCLK | DCLK (PA14) | ST-Link SWCLK | |
| GND | GND | ST-Link GND | |
| 3.3V | 3.3 | ST-Link 3.3V | Only while programming; run the node from USB |
| NRST | R | ST-Link RST (optional) | Disconnect after flashing: a loose RST wire causes `Reset cause: PIN` |
| UART TX | PA9 | Arduino Uno pin 1 (TX→1), Uno RESET to GND | Log, 115200 8N1, 3.3 V level |
| UART RX | PA10 | not used | |
| GND | G | Arduino GND | Common ground for the log |

## On the board

| Function | Pin | Note |
|---|---|---|
| LED | PC13 | Active low. Mesh: toggles on every data frame delivered or forwarded; error codes at start (2 / 3 / 4 flashes, see `hardware.md`) |
| Crystal | PD0 / PD1 | 8 MHz HSE, PLL ×9 = 72 MHz |

## Flash

| Address | Use |
|---|---|
| 0x08000000 – 0x0800EFFF | Firmware (about 32 KB used; must end before 0x0800F000, checked at start) |
| 0x0800F000 – 0x0800F7FF | Replay checkpoints, pages A / B (`platform/stm32/port/replay_store.c`) |
| 0x0800F800 – 0x0800FFFF | Boot counter, pages A / B (`platform/stm32/port/boot_counter.c`). A full chip erase resets it |

Both stores use `core/flash_log.c`: records are appended, and a page is erased only when the other page already holds the newest data, so a power cut cannot lose it. Addresses: `platform/stm32/port/flash_port.h`.
