# ZED-X20P RTK base and rover

The base station’s ESP32 dashboard makes it easy to prepare a survey for NOAA OPUS. Record raw observations from the ZED-X20P, download the capture, and convert it to RINEX in your browser.

For real-time positioning, the base ESP32 sends RTCM corrections over LoRa to the rover ESP32. The rover’s ZED-X20P applies those corrections and streams its position over USB.

[Base station](#base-station) · [Rover](#rover) · [Build one or both](#platformio-build-selection) · [Illustrated OPUS guide](docs/SURVEY.md)

## Base station

**Capture raw u-blox satellite observations on the base, download the UBX file, and turn it into RINEX in your browser.** This is a working, validated example. The ESP32 serves the converter on its own survey page. Your phone or computer runs the conversion locally. Once the firmware is installed, a modern browser is the only software you need for capture, download, and conversion.

```text
ZED-X20P observations -> base microSD (.ubx) -> download over base Wi-Fi
    -> select the UBX on the ESP32 survey page -> browser creates RINEX
    -> switch to internet access -> upload RINEX to NOAA OPUS
```

In field validation, RINEX 2.11 exports at 10-second and 30-second intervals from the same u-blox recording both produced production OPUS Static solutions. The coordinates agreed at the precision printed in the reports. For comparison, a documented Septentrio AsteRx workflow starts with a downloaded SBF log, installs RxTools, and opens the log in SBF Converter or runs `sbf2rin`. Here the converter opens with the base webpage. [Septentrio RxTools manual, chapter 4](https://www.septentrio.com/system/files/support/rxtools_v25.0.0_user_manual.pdf#page=90) · [AsteRx SB3 Pro+ reference guide](https://www.septentrio.com/system/files/support/asterx_sb3_pro_firmware_v4.10.1_reference_guide.pdf#page=40)

<img src="docs/photos/base.jpg" alt="Tripod-mounted base with survey antenna, electronics enclosure and USB power bank" width="420">

### Why survey a stationary base with OPUS?

RTK measures the rover’s position relative to the base. The coordinate the base broadcasts anchors that measurement on the map. If the base’s assigned position shifts a meter east, nearby rover positions can shift roughly a meter east too, even while the rover reports an RTK fixed solution.

NOAA’s **Online Positioning User Service (OPUS)** uses observations from a stationary antenna and continuously operating reference stations to estimate the position of your survey mark in a published geodetic reference frame. You upload the RINEX file after the recording finishes. NOAA processes it and emails a position and quality report. The real-time LoRa link works independently of this service. [How NOAA OPUS works](https://www.ngs.noaa.gov/OPUS/about.jsp)

For an antenna that stays on the same mount, you can do that survey once, review the solution, then choose **Base antenna position → Specified antenna position** on the dashboard. Save the **antenna reference point** coordinate in the intended frame. If you gave OPUS a nonzero antenna height, its mark is below the antenna, so account for that height before entering the antenna coordinate. The base can now reuse that position after restarts, keeping rover tracks and mapped boundaries tied to the same reference. A moved antenna needs its new position.

**When two bases must agree, or a rover needs an absolute position, survey each base in the same reference frame.** Imagine parking a rover on the same mark and switching its correction source from Base A to Base B. Each base occupies a different spot and should broadcast its own surveyed antenna coordinate. RTK resolves the rover’s displacement from the selected base. Combining that displacement with an OPUS-derived base coordinate places the rover in the shared geodetic frame. The two rover readings should then agree within the uncertainty of the base surveys and rover fixes. Use a consistent frame and coordinate epoch across stations, and check the result on a common mark.

**OPUS is optional for a local map.** For work in one yard, the base can run **survey-in**, estimate its own position, and start sending corrections. A fresh survey-in can shift the map origin between sessions. The mower example below shows how a repeatable physical reference can absorb that shift.

### Base bill of materials

| Qty | Part | Detail |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | PlatformIO board `wemos_d1_mini32`, with USB data cable |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871. Connect UART1 to the base ESP32. |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use coax with a TNC male plug at the antenna. Measure the antenna reference-point height above the mark. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | SX1276 radio on the ESP32 SPI bus. Transmits RTCM corrections to the rover. |
| 1 | [Adafruit MicroSD card breakout board+](https://www.adafruit.com/product/254) | Product 254. Connect to the base ESP32 over HSPI as shown below. |
| 1 | 16 GB microSDHC card | Format as FAT32 and reserve it for survey recordings. |
| 1 set | Power supply, wiring, enclosure, and stable antenna mount | The pictured base uses a USB power bank and tripod. Size the 3.3 V supply for radio transmit peaks. |

### Base ASCII schematic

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

### Flash and use the base

1. Install PlatformIO Core or PlatformIO IDE for VS Code. Open the directory containing `platformio.ini`. Connect the **base ESP32 USB** to the computer using a data cable.
2. Run `pio device list` to identify the port. In the example below, replace `COM47` with that port. From VS Code, the equivalent task is **PlatformIO → Project Tasks → base → General → Upload** with only the intended ESP32 connected.
3. Join **RTK-BASE** with the release setup password **x20p-base-setup** and open [the base dashboard](http://192.168.4.1/). For ordinary RTK, check receiver status, base position, and RTCM transmissions. For raw recording, select **Open survey page**.

```sh
pio run -e base -t upload --upload-port COM47
pio device monitor --port COM47 --baud 115200
```

Use a dedicated card with room for the session. The firmware can automatically format a detected full or unusable card during idle maintenance or start-up checks. Keep the base powered and stationary. LoRa corrections pause while recording raw observations and resume after the receiver returns to base mode. [Step-by-step survey and conversion guide](docs/SURVEY.md)

## Rover

The rover receives RTCM fragments over LoRa, reassembles and checks the frames, and sends the corrections to its own ZED-X20P. Connect the receiver’s USB port to a Raspberry Pi or another host for **10 Hz NMEA GGA and RMC**.

<img src="docs/photos/rover.jpg" alt="Mobile rover with a disc GNSS antenna mounted above the blue electronics enclosure" width="720">

### Field example without opus survey: align relative RTK a mowing session to a tree

For some mowing sessions, the operator lets the **base** survey itself in, waits for a fixed RTK solution at the **rover**, then backs the mower against the same tree in the same spot and orientation. That parked pose has a known position in the mower’s saved map. The mower software uses the difference between the saved position and today’s measured position as a translation for the session.

```text
Rover latitude / longitude / height
    -> convert to local Cartesian meters on the map's axes
    -> add this session's offset
    -> position in the mower's autonomous operating coordinate system

offset         = saved position at tree - measured position at tree
mower position = current Cartesian position + offset
```

For example, if the parked antenna belongs at (12.0, 8.0) m in the map and reads (12.7, 7.6) m today, add (-0.7, +0.4) m to each position this session. Use the same projection, axis directions, and point on the mower each time. Returning with the same heading matters when the GNSS antenna sits forward of the bumper touching the tree. A single reference point corrects translation only. The mower software must already know the map orientation, or establish it using heading or a second known point. This alignment happens on the mower’s host after it receives GNSS output.

The tree gives the mower a repeatable place in this yard. If a second rover needs to report the same latitude and longitude there, or if the mower must follow boundaries surveyed by another system, use base coordinates tied to the same geodetic frame as those data. That is where an OPUS-surveyed base earns its keep: its corrections let each rover carry the shared reference into its own position solution.

### Rover bill of materials

| Qty | Part | Detail |
|---:|---|---|
| 1 | WeMos D1 Mini ESP32 | Same board target as the base, with USB data cable for flashing |
| 1 | [SparkFun ZED-X20P (Qwiic) breakout](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html) | GPS-28871. UART1 receives corrections and the receiver USB port outputs NMEA. |
| 1 | [SparkFun SPK6618H L1/L2/L5 survey antenna](https://www.sparkfun.com/gnss-multi-band-l1-l2-l5-surveying-antenna-tnc-spk6618h.html) | GPS-21801. Use coax with a TNC male plug at the antenna and mount it with a clear sky view. |
| 1 each | [NiceRF LoRa1276-915 module](https://www.nicerf.com/lora-module/sx1276-lora-module-lora1276.html) and matched antenna | Receives RTCM corrections. Use the same radio settings as the base. |
| 1 set | Regulated supply, wiring, and mount | Common ground across ESP32, GNSS and radio |
| Optional | USB host and second USB data cable | A Raspberry Pi can read NMEA from the receiver. The ESP32 runs the RTK link independently. |

### Rover ASCII schematic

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

### Flash and use the rover

1. Connect the **rover ESP32 USB** and find its port with `pio device list`. Replace `COM12` below with the actual rover port. In VS Code choose **PlatformIO → Project Tasks → rover → General → Upload**.
2. Join **RTK-ROVER** with the release setup password **x20p-rover-setup** and open [the rover dashboard](http://192.168.4.1/). With the base transmitting, check that received packets and forwarded RTCM frames increase. Monitor correction age and RTK float/fixed status.
3. To read position on Linux, connect **ZED-X20P USB** to the host, identify the receiver under `/dev/serial/by-id/`, and open that device to read GGA/RMC sentences.

```sh
pio run -e rover -t upload --upload-port COM12
pio device monitor --port COM12 --baud 115200
```

## PlatformIO build selection

Run these commands from the directory containing `platformio.ini`. PlatformIO installs the ESP32 Arduino framework and role-specific dependencies on first build.

| Build | Command | Application image |
|---|---|---|
| Base only | `pio run -e base` | `.pio/build/base/firmware.bin` |
| Rover only | `pio run -e rover` | `.pio/build/rover/firmware.bin` |
| Both explicitly | `pio run -e base -e rover` | Both files above |
| Project defaults | `pio run` | Both, as shipped |

To choose what a plain `pio run` builds, edit the existing `[platformio]` section. Set `default_envs` to `base`, `rover`, or the comma-separated pair shown here.

```ini
[platformio]
default_envs = base, rover
```

Building both creates two independent images. **Flash each ESP32 with its named environment and port.** On Linux or macOS substitute the serial device path for the Windows COM port. Close an open serial monitor before uploading. The base build embeds the browser UI automatically.

The release download includes separate `base-ota.bin` and `rover-ota.bin` application images for the **Firmware update** panel of a board already running this dashboard. For a blank board use the USB PlatformIO commands above, which also install the bootloader and partition table.

Both radios use the settings in [AppConfig.h](include/AppConfig.h). The project setting is **928.4 MHz**, 250 kHz bandwidth and 20 dBm configured transmit power. Before powering the radios, select a frequency, bandwidth and power permitted at your location and rebuild both roles with matching settings. Set your own dashboard Wi-Fi passphrases in the same file before field deployment.
