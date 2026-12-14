# ZED-X20P RTK base and rover

I built this **offline RTK base station and rover** to guide my autonomous mower. When I map the edge of the lawn, I want the mower to find that same edge next week, even after the base restarts. Surveying the base with [NOAA OPUS](https://www.ngs.noaa.gov/OPUS/about.jsp) helps keep those coordinates consistent. I’ve included the firmware, parts lists, and wiring diagrams for both units, along with an [Illustrated OPUS guide](docs/SURVEY.md).

Both units use a u-blox ZED-X20P GNSS receiver, an SX1276 radio, and a WeMos D1 Mini ESP32 that hosts its own Wi-Fi access point and dashboard. The stationary base broadcasts RTCM corrections over LoRa to **one or more rovers**. Each rover combines those corrections with its own satellite measurements and streams its position over USB.

Real-time kinematic (RTK) positioning measures the rover’s location relative to the base. A fresh survey-in can shift the base’s estimated position and move the entire rover track on the map. For a single yard, I can [realign the map using a tree](#relative-rtk-without-an-opus-survey). With OPUS, I can save a precise base position and reuse it whenever the antenna returns to the same spot and height.

**This project’s main contribution is a validated UBX-to-RINEX converter that runs entirely in your browser.** Keep the antenna stationary while the ESP32 records about four hours of raw GNSS data to microSD. Download the UBX file and convert it to RINEX on the base’s webpage. Only the upload to OPUS requires internet access. NOAA compares your observations with data from reference stations and emails you a position and quality report.

[Base station](#base-station) · [Rover](#rover) · [Build options](#build-options) · [Credits](#credits) · [License](#license)

## Base station

**The ESP32 serves the recording controls and converter from its own webpage.** Once you’ve flashed the firmware, a modern browser is all you need.

1. **Record offline.** Select **Open survey page** and set the recording duration. For OPUS Static, allow more than two hours. The ESP32 saves raw u-blox observations to microSD and stops automatically. **Once recording starts, you can disconnect your phone or computer.** Keep the base powered and the antenna stationary.
2. **Convert in your browser.** Reconnect, download the UBX file and diagnostic JSON, then select both on the survey page to export RINEX.
3. **Submit to OPUS.** Connect to the internet, upload the RINEX file, and review NOAA’s emailed report.

**LoRa corrections pause during recording** and resume when the receiver returns to base mode.

| OPUS workflow | RINEX export |
|---|---|
| [Production OPUS Static](https://www.ngs.noaa.gov/OPUS/) | **RINEX 2.11** (GPS L1/L2). Use 30-second intervals. NOAA reported the same coordinates for 10- and 30-second exports of the same recording. |
| [Multi-GNSS OPUS beta](https://beta.ngs.noaa.gov/OPUS/) | **RINEX 3.04** preserves signals from multiple constellations, including L5 when recorded. Check beta requirements and keep the UBX for future exports. |

For comparison, Septentrio’s [AsteRx](https://www.septentrio.com/system/files/support/asterx_sb3_pro_firmware_v4.10.1_reference_guide.pdf#page=40) workflow uses installed [RxTools software](https://www.septentrio.com/system/files/support/rxtools_v25.0.0_user_manual.pdf#page=90) to convert SBF logs. Here, the converter loads with the survey page.

<img src="docs/photos/base.jpg" alt="Tripod-mounted base with survey antenna, electronics enclosure and USB power bank" width="420">

### Why survey a stationary base with OPUS?

RTK measures the rover’s position relative to the base. A one-meter error in the base coordinates can shift the entire rover track by a meter.

OPUS compares your observations with data from reference stations. Survey each site in the same reference frame and epoch to **switch bases without remapping boundaries**. Reuse a site’s coordinates when the antenna returns to the same point and height.

[Save the antenna reference point (ARP)](docs/SURVEY.md#11-save-the-antenna-position) on the dashboard. Add the antenna height you entered in OPUS to the reported ellipsoid height (`EL HGT`). For example, **150.000 m + 1.500 m = 151.500 m**. If you entered zero, use `EL HGT` unchanged.

**OPUS is optional for local work.** See how I [use survey-in and a tree to align my mower’s map](#relative-rtk-without-an-opus-survey).

### Parts

| Qty | Part | Notes |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | `wemos_d1_mini32` and USB data cable |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871, UART1 to ESP32 |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use a TNC male plug at the antenna and measure ARP height above the mark. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | SX1276 transmitter, SPI |
| 1 | [Adafruit microSD breakout #254](https://www.adafruit.com/product/254) | HSPI |
| 1 | 16 GB microSDHC card | FAT32, dedicated to surveys |
| 1 set | Power supply, wiring, enclosure, stable mount | USB power bank and tripod shown. Allow for radio transmit peaks on the 3.3 V supply. |

> [!WARNING]
> Back up recordings before reusing the card. While idle, the base may automatically format a full, unformatted, or unusable card, erasing its files.

### Wiring

```text
GNSS survey antenna -- coax --> ZED-X20P antenna input
ZED-X20P UART1                      WeMos D1 Mini ESP32 (base)
  TX (module pin 42)  ------------> GPIO16 / RX2
  RX (module pin 43)  <------------ GPIO17 / TX2
  GND                 ------------- GND

NiceRF LoRa1276-915                 WeMos D1 Mini ESP32 (VSPI)
  SCK   <-------------------------- GPIO18
  MISO  --------------------------> GPIO19
  MOSI  <-------------------------- GPIO23
  NSS   <-------------------------- GPIO5
  RESET <-------------------------- GPIO26
  DIO0  --------------------------> GPIO27
  VCC   --------------------------- regulated 3.3 V
  GND   --------------------------- GND
  ANT   --------------------------- matched LoRa antenna

Adafruit #254 microSD               WeMos D1 Mini ESP32 (HSPI)
  CS       <----------------------- GPIO25
  DI/MOSI  <----------------------- GPIO13 / TCK
  DO/MISO  -----------------------> GPIO32
  CLK      <----------------------- GPIO14 / TMS
  5V       ------------------------ regulated 5 V
  GND      ------------------------ GND
  3V, CD                            leave open with this 5 V hookup
```

Use 3.3 V logic and a common ground. Power the GNSS breakout through its specified input, leave `D_SEL` open/high for UART1, and attach the LoRa antenna before powering up.

**Wire the SD clock to TMS / GPIO14.** The header pin marked **CLK** serves the ESP32’s internal flash.

### Build and flash

Connect the **base ESP32** by USB. From the [PlatformIO project folder](#build-options), run `pio device list` and replace `COM47` with the listed port. The monitor command is optional.

```sh
pio run -e base -t upload --upload-port COM47
pio device monitor --port COM47 --baud 115200
```

Join **RTK-BASE** with `x20p-base-setup` and open [the base dashboard](http://192.168.4.1/). Check receiver status, base position, and RTCM transmissions. For an OPUS recording, select **Open survey page**.

## Rover

Each rover reassembles and checks the RTCM frames before forwarding them to its ZED-X20P. All rovers use the same radio settings and shared rover address.

Connect the **ZED-X20P USB port** to a Raspberry Pi or another host for **NMEA GGA and RMC at 10 Hz**. Use the **ESP32 USB port** for flashing and console output.

<img src="docs/photos/rover.jpg" alt="Mobile rover with a disc GNSS antenna mounted above the blue electronics enclosure" width="720">

*My third-generation autonomous mower uses four-wheel drive without skid steering. A Kalman filter combines GNSS, IMU, wheel odometry, and lidar-inertial odometry to maintain positioning when GNSS drops out.*

### Relative RTK without an OPUS survey

A fresh base survey-in can shift the mower’s coordinates between sessions. Once the rover has an RTK fix, I back the mower against a tree, matching the spot and heading I used when mapping the yard. The mower software converts latitude, longitude, and height to local Cartesian coordinates in meters, then applies one offset for the session.

```text
offset         = saved position at tree - measured position at tree
mower position = current Cartesian position + offset
```

If the saved position is **(12.0, 8.0) m** and today’s reading is **(12.7, 7.6) m**, add **(−0.7, +0.4) m** to each reading.

Use the same projection, axes, and antenna reference point each time. **One point corrects translation only.** If the map orientation is unknown, use a heading or a second known point.

### Parts

| Qty | Part | Notes |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | `wemos_d1_mini32` and USB data cable |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871, UART1 for corrections, USB for NMEA |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use a TNC male plug at the antenna and mount it with a clear sky view. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | SX1276 receiver, SPI |
| 1 set | Regulated supply, wiring, mount | Common ground for ESP32, receiver, and radio |
| Optional | USB host and second USB data cable | For reading NMEA. The RTK link runs independently. |

### Wiring

```text
GNSS antenna -- coax --> ZED-X20P antenna input
ZED-X20P UART1                      WeMos D1 Mini ESP32 (rover)
  TX (module pin 42)  ------------> GPIO16 / RX2
  RX (module pin 43)  <------------ GPIO17 / TX2  (RTCM to receiver)
  GND                 ------------- GND

NiceRF LoRa1276-915                 WeMos D1 Mini ESP32 (VSPI)
  SCK   <-------------------------- GPIO18
  MISO  --------------------------> GPIO19
  MOSI  <-------------------------- GPIO23
  NSS   <-------------------------- GPIO5
  RESET <-------------------------- GPIO26
  DIO0  --------------------------> GPIO27
  VCC   --------------------------- regulated 3.3 V
  GND   --------------------------- GND
  ANT   --------------------------- matched LoRa antenna

WeMos D1 Mini ESP32 USB <--- USB data ---> computer       (firmware / console)
ZED-X20P USB            ---- USB NMEA ---> Raspberry Pi   (position output)
```

Use 3.3 V UART signals and leave `D_SEL` open/high. Follow the GNSS breakout’s power specifications. If USB powers the receiver, connect UART and ground but keep regulator outputs separate. Attach the LoRa antenna before powering up.

### Build and flash

Connect the **rover ESP32** by USB. From the [PlatformIO project folder](#build-options), run `pio device list` and replace `COM12` with the listed port. The monitor command is optional.

```sh
pio run -e rover -t upload --upload-port COM12
pio device monitor --port COM12 --baud 115200
```

Join **RTK-ROVER** with `x20p-rover-setup` and open [the rover dashboard](http://192.168.4.1/). With the base transmitting, check that packet and forwarded RTCM counts rise. Monitor correction age and RTK float/fixed status.

On Linux, find the **ZED-X20P USB** device under `/dev/serial/by-id/` to read GGA and RMC.

## Build options

Install PlatformIO Core or PlatformIO IDE for VS Code and open the folder containing [`platformio.ini`](platformio.ini). PlatformIO installs dependencies automatically and bundles the dashboard with each build.

| Target | Command | Output |
|---|---|---|
| Base | `pio run -e base` | `.pio/build/base/firmware.bin` |
| Rover | `pio run -e rover` | `.pio/build/rover/firmware.bin` |
| Both | `pio run -e base -e rover` | Both images above |
| Default | `pio run` | Targets listed in `default_envs` |

`pio run` builds both images by default. For one target, change `default_envs` to `base` or `rover` in the existing `[platformio]` section.

```ini
[platformio]
default_envs = base, rover
```

- **First flash.** Use the [base](#build-and-flash) or [rover](#build-and-flash-1) USB commands to install the bootloader, partition table, and application. Close the serial monitor first. On Linux or macOS, replace the COM port with the device path.
- **VS Code.** Connect only the intended ESP32 and choose **PlatformIO → Project Tasks → base or rover → General → Upload**.
- **Dashboard updates.** On a board already running this dashboard, open **Firmware update** and select the matching [release image](https://github.com/thefatmoop/esp32-x20p-rtk/releases) (`base-ota.bin` or `rover-ota.bin`).

### Radio choice

The default channel is **927.000 MHz** with 250 kHz bandwidth and 20 dBm transmit power. Check local limits before transmitting. Set radio parameters and your own Wi-Fi passphrases in [AppConfig.h](include/AppConfig.h). If you change the channel, rebuild and update the base and all rovers together.

I used [SX1276 modules](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) because I had a bunch lying around. For a new design, I’d choose the [Semtech LR2021](https://www.semtech.com/products/wireless-rf/lora-plus/lr2021) for its higher transmit power (up to +22 dBm) and better published sensitivity. Link budget gains depend on the setup and local power limits. Switching requires a compatible driver and wiring changes.

### Receiver choice

I tested both units with the ZED-X20P. The [u-blox ZED-F9P-05B](https://content.u-blox.com/sites/default/files/documents/ZED-F9P-05B_DataSheet_UBXDOC-963802114-12824.pdf) is a strong candidate for OPUS Static because it provides raw GPS L1/L2 observations. Both builds enable L5 on the X20P. Switching to the F9P requires adjusting the signal settings and testing both units.

## Credits

| Contribution | Credits |
|---|---|
| Build tools and framework | [PlatformIO](https://platformio.org/) and Espressif’s [Arduino-ESP32](https://github.com/espressif/arduino-esp32) |
| Radio and storage | Mike McCauley’s [RadioHead](https://www.airspayce.com/mikem/arduino/RadioHead/) and Bill Greiman’s [SdFat](https://github.com/greiman/SdFat) |
| Reference conversions | [RTKLIB](https://github.com/tomojitakasu/RTKLIB) and [RTKLIB Explorer](https://github.com/rtklibexplorer/RTKLIB) |
| RINEX validation and test data | [GeoRinex](https://github.com/geospace-code/georinex) and a [pyubx2 RAWX recording](https://github.com/semuconsulting/pyubx2/blob/c0ad044056b6357c1538c813f1456ada3b00beec/tests/pygpsdata-RXMRAWX.log) |
| Survey processing | [NOAA OPUS](https://www.ngs.noaa.gov/OPUS/), operated by the National Geodetic Survey |

## License

Copyright © 2026 [thefatmoop](https://github.com/thefatmoop). Licensed under the [GNU General Public License version 3 only](LICENSE) (`GPL-3.0-only`), without warranty. Third-party components retain their own [licenses and notices](docs/THIRD_PARTY.md).
