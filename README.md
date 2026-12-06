# ESP32 LoRa Digital ID Badge & Communicator

An offline peer-to-peer **Digital ID Card & 433 MHz LoRa Communicator** built with an **ESP32**, **ILI9341 240×320 TFT display** (portrait mode), **RA-02 (`SX1278`) LoRa transceiver**, and **3-button navigation**.

![ESP32 LoRa Digital ID Badge 240x320 Portrait UI](docs/ui_preview.png)

## Features
- **Portrait Digital ID Badge (`240×320`)**: Displays organization, badge number, initials avatar, name, role, blood group, node ID, deterministic visual badge pattern, live status toggle (`AVAIL` / `BUSY` / `SOS!`), and one-click SOS alert.
- **LoRa Comms (`433 MHz`)**: Send quick replies (`OK / COPY`, `MEET ME`, `NEED HELP`), compose custom messages via a 3-button on-screen keyboard (`A–Z`, `0–9`, punctuation), or send/receive messages over USB Serial (`115200` baud).
- **Nearby Nodes Discovery**: Periodic 15s LoRa beacons list nearby badges with status, RSSI (`dBm`), role, and last-seen age; select any peer to send a direct `PING!`.
- **SOS Emergency Overlay**: Incoming SOS broadcasts trigger a full-screen red alert with sender details and `ACK & DISMISS`.

## Hardware Wiring

### 1. Push Buttons (`INPUT_PULLUP`, Active LOW to `GND`)
| Button | ESP32 GPIO | Action |
| :--- | :---: | :--- |
| `BTN_PREV` | `13` | Move focus Up / Left (hold to repeat) |
| `BTN_NEXT` | `14` | Move focus Down / Right (hold to repeat) |
| `BTN_SELECT` | `16` | Activate focused button, key, tab, peer ping, or SOS ACK |

### 2. RA-02 (`SX1278` 433 MHz) LoRa Module (HSPI)
| Signal | ESP32 GPIO |
| :--- | :---: |
| `SCK` | `25` |
| `MISO` | `26` |
| `MOSI` | `27` |
| `NSS (SS)` | `33` |
| `RST` | `32` |
| `DIO0` | `35` |
| `VCC` | `3.3V` |
| `GND` | `GND` |

> **Warning:** Power the RA-02 strictly from `3.3V` (not `5V`) and always attach a 433 MHz antenna before powering on.

### 3. ILI9341 `240×320` TFT Display (`TFT_eSPI` `User_Setup.h`)
| Signal | ESP32 GPIO |
| :--- | :---: |
| `SCLK` | `18` |
| `MISO` | `19` |
| `MOSI` | `23` |
| `CS` | `15` |
| `DC` | `2` |
| `RST` | `4` |
| `BL` | `22` |

## Setup & Configuration
1. Install the **ESP32** board package in Arduino IDE (`ESP32 Dev Module`).
2. Install libraries:
   - `TFT_eSPI` (configure `User_Setup.h` with `ILI9341_DRIVER`, `240×320`, and the SPI pins above)
   - `LoRa` (by Sandeep Mistry)
3. Customize the profile constants at the top of `esp32_lora_id_badge_arduino.ino` for each badge (`NODE_ID`, `CARD_NAME`, `CARD_ROLE`, `CARD_ORG`, `CARD_BADGE_NO`, `CARD_BLOOD_GRP`, `CARD_INITIALS`).
4. Upload to each ESP32.
