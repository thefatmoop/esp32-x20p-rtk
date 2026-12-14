# ZED-X20P RTK base and rover

NOAA [OPUS](https://www.ngs.noaa.gov/OPUS/about.jsp) lets you determine a stationary GNSS base’s position using established reference stations. Saving and reusing that position helps rover coordinates stay consistent across restarts and agree with other bases and maps in the same reference frame. Follow the [Illustrated OPUS guide](docs/SURVEY.md) to record raw observations, convert them to RINEX, and submit the file to NOAA.

**This project’s main contribution is a validated UBX-to-RINEX converter that runs entirely in your web browser.** **The ESP32 serves the recording controls and converter from its own webpage.** Capture raw u-blox observations on the base’s SD card, download the UBX file, then select it on that page to produce RINEX. Once the firmware is installed, a modern browser is all you need for recording, download, and conversion.

**Recording continues offline with no computer or phone connected.** After you start a session, the ESP32 writes observations directly to the base’s SD card and stops automatically after the selected duration. You can close the browser, disconnect Wi-Fi, or turn off your computer. Keep the base powered and the antenna stationary, then reconnect later to download the recording.

The converter provides two export paths from the same capture.

| OPUS workflow | Export | Purpose |
|---|---|---|
| Current production OPUS | RINEX 2.11 | GPS L1/L2 observations. This project’s exports have produced successful OPUS Static solutions. |
| Next-generation OPUS, currently in beta | RINEX 3.04 | Retains supported observations from multiple constellations, including recorded L5, for testing the upcoming multi-GNSS workflow. |

NOAA is evaluating its next-generation OPUS service for future production use through the beta site. Check the beta site’s current requirements and service notices before testing RINEX 3.04. Keep the original UBX so you can export it again as the service evolves. [Production OPUS](https://www.ngs.noaa.gov/OPUS/) · [OPUS beta](https://beta.ngs.noaa.gov/OPUS/)

The RTK setup operates offline. The base and each rover use a WeMos D1 Mini ESP32, and each ESP32 hosts its own Wi-Fi access point for its dashboard. The base broadcasts RTCM corrections over LoRa to one or more rovers using matching radio settings and the shared rover address. Each rover’s ZED-X20P applies the corrections and streams position over its own USB port. Recording, downloads, and RINEX conversion also work offline. Internet access is only needed when you submit the RINEX file to NOAA OPUS.

**Receiver choice.** I built and tested the base and rover with the ZED-X20P. The [u-blox ZED-F9P-05B](https://content.u-blox.com/sites/default/files/documents/ZED-F9P-05B_DataSheet_UBXDOC-963802114-12824.pdf) would be a strong alternative for OPUS Static because it provides the raw GPS L1/L2 observations the converter needs. Both firmware builds enable L5 on the X20P, so switching to this F9P model would require adjusting the signal settings and testing both units.

[Base station](#base-station) · [Rover](#rover) · [Build options](#build-options) · [Credits](#credits) · [License](#license)

## Base station

The base records raw ZED-X20P observations directly to microSD. Start a session from its webpage, leave the antenna stationary, and reconnect when recording finishes. **LoRa corrections pause during raw recording** and resume after the receiver returns to base mode.

```text
ZED-X20P observations -> base microSD (.ubx) -> download over base Wi-Fi
    -> select the UBX on the ESP32 survey page -> browser creates RINEX
    -> switch to internet access -> upload RINEX to NOAA OPUS
```

In field validation, RINEX 2.11 exports at 10-second and 30-second intervals from the same recording both produced production OPUS Static solutions. Their coordinates agreed at the precision printed in the reports.

The browser workflow brings capture and conversion into one interface. For comparison, Septentrio documents an AsteRx workflow that converts downloaded SBF logs using an installed RxTools application, either SBF Converter or `sbf2rin`. Here, opening the base webpage also loads the converter. [Septentrio RxTools manual, chapter 4](https://www.septentrio.com/system/files/support/rxtools_v25.0.0_user_manual.pdf#page=90) · [AsteRx SB3 Pro+ reference guide](https://www.septentrio.com/system/files/support/asterx_sb3_pro_firmware_v4.10.1_reference_guide.pdf#page=40)

<img src="docs/photos/base.jpg" alt="Tripod-mounted base with survey antenna, electronics enclosure and USB power bank" width="420">

### Why survey a stationary base with OPUS?

RTK measures the rover’s position relative to the base. The coordinate the base broadcasts anchors that measurement on the map. If the base’s assigned position shifts a meter east, nearby rover positions can shift roughly a meter east too, even while the rover reports an RTK fixed solution.

NOAA’s **Online Positioning User Service (OPUS)** uses observations from a stationary antenna and continuously operating reference stations to estimate the position of your survey mark in a published geodetic reference frame. You upload the RINEX file after the recording finishes. NOAA processes it and emails a position and quality report. The real-time LoRa link works independently of this service. [How NOAA OPUS works](https://www.ngs.noaa.gov/OPUS/about.jsp)

After reviewing the OPUS solution, open **Base antenna position** on the dashboard and choose **Specified antenna position**. The base needs the coordinates of the **antenna reference point (ARP)** in your chosen reference frame. The dashboard does not transform reference frames.

Choose **Latitude / longitude / height**. If you entered a nonzero antenna height in OPUS, the report gives the position of the mark below the antenna. Add the antenna height you entered in OPUS to the mark’s ellipsoid height (`EL HGT`). For example, if the mark is at **150.000 m** and the ARP is **1.500 m** directly above it, enter **151.500 m**. If you entered **0.000 m** in OPUS, `EL HGT` already refers to the ARP. Use it as given.

Select **Save and use antenna position** to reuse the position after restarts. The [illustrated guide](docs/SURVEY.md#11-save-the-antenna-position) walks through both height cases and the ECEF option.

**You can relocate the base and keep using the same surveyed boundaries and rover maps.** Enter the correct antenna coordinate at the new location in the same reference frame. If you return to a previously surveyed mount at the same antenna height, you can reuse its coordinate. A new location needs a coordinate established by OPUS or another survey method. Keeping those coordinates tied to a common reference lets you move the base without remapping the operating area.

**For consistent absolute rover positions, survey each base in the same reference frame and coordinate epoch.** Each base broadcasts its own antenna coordinate, and RTK resolves the rover’s displacement from that base. A rover parked on the same mark should then report matching coordinates when switching between Base A and Base B, within the uncertainty of the base surveys and rover fixes. Check that agreement on a common mark before relying on it.

**OPUS is optional for a local map.** For work in one yard, the base can run **survey-in**, estimate its own position, and start sending corrections. A fresh survey-in can shift the reported rover coordinates between sessions. The [mower example below](#relative-rtk-without-an-opus-survey) shows how a repeatable physical reference can compensate for that shift.

### Parts

| Qty | Part | Detail |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | PlatformIO board `wemos_d1_mini32`, with USB data cable |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871. Connect UART1 to the base ESP32. |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use coax with a TNC male plug at the antenna. Measure the antenna reference-point height above the mark. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | SX1276 radio on the ESP32 SPI bus. Transmits RTCM corrections to one or more rovers. |
| 1 | [Adafruit MicroSD card breakout board+](https://www.adafruit.com/product/254) | Product 254. Connect to the base ESP32 over HSPI as shown below. |
| 1 | 16 GB microSDHC card | Format as FAT32 and reserve it for survey recordings. |
| 1 set | Power supply, wiring, enclosure, and stable antenna mount | The pictured base uses a USB power bank and tripod. Size the 3.3 V supply for radio transmit peaks. |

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

Use 3.3 V logic and common ground. Power the GNSS breakout through its specified supply input. Leave X20P `D_SEL` open/high for UART1. Wire SD clock to **TMS / GPIO14**. The ESP32 header marked **CLK** serves internal flash. Fit the LoRa antenna before powering the radio.

### Build and flash

1. Install PlatformIO Core or PlatformIO IDE for VS Code. Open the directory containing `platformio.ini`. Connect the **base ESP32 USB** to the computer using a data cable.
2. Run `pio device list` to identify the base ESP32 port. Replace `COM47` below with that port, then run the upload command. The second command opens an optional serial monitor. In VS Code, the equivalent upload task is **PlatformIO → Project Tasks → base → General → Upload** with only the intended ESP32 connected.

   ```sh
   pio run -e base -t upload --upload-port COM47
   pio device monitor --port COM47 --baud 115200
   ```

3. After flashing, join **RTK-BASE** with the release setup password **x20p-base-setup** and open [the base dashboard](http://192.168.4.1/). For ordinary RTK, check receiver status, base position, and RTCM transmissions. For raw recording, select **Open survey page**.

Use a dedicated card with room for the session. The firmware may automatically format a detected card that is full, unformatted, or unusable while idle, erasing its files. Download recordings you want to keep. Follow the [Illustrated OPUS guide](docs/SURVEY.md) for recording, conversion, and submission.

## Rover

Each rover receives the base’s RTCM stream over LoRa, reassembles and checks the frames, and passes the corrections to its ZED-X20P. Several rovers can listen to the same base simultaneously using the supplied rover firmware and matching radio settings. Connect the ZED-X20P’s USB port to a Raspberry Pi or another host to read **NMEA GGA and RMC position messages at 10 Hz**. The rover ESP32’s Wi-Fi access point provides local dashboard access.

<img src="docs/photos/rover.jpg" alt="Mobile rover with a disc GNSS antenna mounted above the blue electronics enclosure" width="720">

*Third-generation autonomous mower with four-wheel, non-skid-steer drive and Kalman fusion of GNSS, IMU, wheel odometry, and lidar-inertial odometry for robust positioning in GNSS-denied areas.*

### Relative RTK without an OPUS survey

For some mowing sessions, I let the **base** complete survey-in, wait for a fixed RTK solution at the **rover**, then back the mower against the same tree in the same spot and orientation. That parked position is known in the mower’s saved map. The mower software calculates the difference between the saved position and today’s measured position and applies that offset throughout the session.

```text
Rover latitude / longitude / height
    -> convert to local Cartesian meters on the map's axes
    -> add this session's offset
    -> position in the mower's autonomous operating coordinate system

offset         = saved position at tree - measured position at tree
mower position = current Cartesian position + offset
```

For example, if the parked antenna belongs at (12.0, 8.0) m in the map and reads (12.7, 7.6) m today, add (-0.7, +0.4) m to each position this session. Use the same projection, axis directions, and point on the mower each time. Returning with the same heading matters when the GNSS antenna sits forward of the bumper touching the tree. A single reference point corrects translation only. The mower software must already know the map orientation, or establish it using heading or a second known point. This alignment happens on the mower’s host after it receives GNSS output.

This lets the mower reuse its yard map after a fresh base survey-in. For shared maps, multiple bases, or boundaries surveyed by another system, an OPUS-surveyed base can tie rover positions to the same geodetic reference as the map.

### Parts

| Qty | Part | Detail |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | Same board target as the base, with USB data cable for flashing |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871. UART1 receives corrections and the receiver USB port outputs NMEA. |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use coax with a TNC male plug at the antenna and mount it with a clear sky view. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | Receives RTCM corrections. Use the same radio settings as the base. |
| 1 set | Regulated supply, wiring, and mount | Common ground across ESP32, GNSS and radio |
| Optional | USB host and second USB data cable | A Raspberry Pi can read NMEA from the receiver. The ESP32 runs the RTK link independently. |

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

Use 3.3 V UART signals, leave `D_SEL` open/high, and follow the breakout’s supply specification. When the USB host powers the receiver, join the grounds and UART signals and keep independent regulator outputs separate. Fit the LoRa antenna before applying power.

### Build and flash

1. Open the project in PlatformIO as described for the base. Connect the **rover ESP32 USB** and find its port with `pio device list`. Replace `COM12` below with that port, then run the upload command. The second command opens an optional serial monitor. In VS Code, the equivalent upload task is **PlatformIO → Project Tasks → rover → General → Upload** with only the intended ESP32 connected.

   ```sh
   pio run -e rover -t upload --upload-port COM12
   pio device monitor --port COM12 --baud 115200
   ```

2. After flashing, join **RTK-ROVER** with the release setup password **x20p-rover-setup** and open [the rover dashboard](http://192.168.4.1/). With the base transmitting, check that received packets and forwarded RTCM frames increase. Monitor correction age and RTK float/fixed status.
3. To read position on Linux, connect **ZED-X20P USB** to the host, identify the receiver under `/dev/serial/by-id/`, and open that device to read GGA/RMC sentences.

## Build options

Run these commands from the directory containing `platformio.ini`. PlatformIO installs the ESP32 Arduino framework and role-specific dependencies on first build.

| Build | Command | Application image |
|---|---|---|
| Base only | `pio run -e base` | `.pio/build/base/firmware.bin` |
| Rover only | `pio run -e rover` | `.pio/build/rover/firmware.bin` |
| Both | `pio run -e base -e rover` | Both files above |
| Project defaults | `pio run` | Both, as shipped |

To choose what a plain `pio run` builds, edit the existing `[platformio]` section. Set `default_envs` to `base`, `rover`, or the comma-separated pair shown here.

```ini
[platformio]
default_envs = base, rover
```

Building both creates two independent images. **Flash each ESP32 with its named environment and port.** On Linux or macOS substitute the serial device path for the Windows COM port. Close an open serial monitor before uploading. The base build embeds the browser UI automatically.

The release download includes separate `base-ota.bin` and `rover-ota.bin` application images for the **Firmware update** panel of a board already running this dashboard. For a blank board use the USB PlatformIO commands above, which also install the bootloader and partition table.

### Radio choice

I used SX1276 modules because I already had a bunch lying around. For a new design, I would choose an **LR2021** for its potential to improve the radio link budget. It offers up to +22 dBm transmit power and better published receive sensitivity than the NiceRF SX1276 module used here. The benefit depends on the module, radio settings, antennas, and permitted transmit power. [Semtech LR2021](https://www.semtech.com/products/wireless-rf/lora-plus/lr2021) · [NiceRF LoRa1276-915](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html)

This firmware uses RadioHead’s SX1276 driver. Using an LR2021 requires a compatible driver and wiring changes.

The base and rover share the radio settings in [AppConfig.h](include/AppConfig.h). The defaults are **927.000 MHz**, 250 kHz bandwidth, and 20 dBm transmit power. Check which settings are permitted at your location before transmitting. If you change the channel, rebuild and update the base and every rover together so they stay on the same frequency. Set your own dashboard Wi-Fi passphrases in the same file before field deployment.

## Credits

[@thefatmoop](https://github.com/thefatmoop) built the base and rover, developed the firmware and browser-based UBX-to-RINEX converter, and tested the recording and submission workflow with NOAA OPUS.

| Contribution | Credits |
|---|---|
| Firmware and build tools | [PlatformIO](https://platformio.org/) builds both firmware images using Espressif’s [Arduino-ESP32](https://github.com/espressif/arduino-esp32) framework. |
| LoRa and storage | Mike McCauley’s [RadioHead](https://www.airspayce.com/mikem/arduino/RadioHead/) handles the radio link. Bill Greiman’s [SdFat](https://github.com/greiman/SdFat) lets the base record to microSD. |
| Converter validation | [RTKLIB](https://github.com/tomojitakasu/RTKLIB) and [RTKLIB Explorer](https://github.com/rtklibexplorer/RTKLIB) provided reference conversions. [GeoRinex](https://github.com/geospace-code/georinex) independently read the exports. The [pyubx2 project](https://github.com/semuconsulting/pyubx2/blob/c0ad044056b6357c1538c813f1456ada3b00beec/tests/pygpsdata-RXMRAWX.log) provided a sample RAWX recording. |
| Survey processing | NOAA’s National Geodetic Survey operates [OPUS](https://www.ngs.noaa.gov/OPUS/), which processed the test submissions. The [survey guide](docs/SURVEY.md) shows its upload interface. |

The validation tools were used during development. You only need a modern browser to convert a recording.

## License

Copyright © 2026 [thefatmoop](https://github.com/thefatmoop).

You may use, modify, and redistribute this project under the [GNU General Public License version 3 only](LICENSE) (`GPL-3.0-only`). The project comes without warranty. Third-party components retain their own [licenses and notices](docs/THIRD_PARTY.md).
