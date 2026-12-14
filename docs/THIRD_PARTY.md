# Third-party software and notices

The [project license](../LICENSE) covers the original project files. The components below retain their upstream licenses. The source links identify the versions used to build the base and rover.

## Firmware

[PlatformIO Espressif 32 6.12.0](https://github.com/platformio/platform-espressif32/releases/tag/v6.12.0) installs the framework and libraries selected in [platformio.ini](../platformio.ini). The [build instructions](../README.md#build-options) cover both targets.

| Component and source | Used by | License and notices |
|---|---|---|
| [RadioHead 1.145](https://www.airspayce.com/mikem/arduino/RadioHead/RadioHead-1.145.zip) by Mike McCauley | Base and rover, SX1276 radio driver | This project uses the [GPLv3](../LICENSE) option in the [RadioHead notice](licenses/RadioHead.txt). |
| [SdFat 2.3.1](https://github.com/greiman/SdFat/tree/2.3.1) by Bill Greiman | Base, microSD storage | [MIT notice](licenses/SdFat.txt) |
| [Arduino-ESP32 2.0.17](https://github.com/espressif/arduino-esp32/tree/2.0.17) by Espressif and the Arduino community | Base and rover, Arduino framework | [GNU LGPL 2.1](licenses/LGPL-2.1.md) or later. Individual files carry their own notices. |
| [ESP-IDF 4.4.7](https://github.com/espressif/esp-idf/tree/v4.4.7) by Espressif and contributors | Base and rover, ESP32 system libraries | [Apache License 2.0](licenses/Apache-2.0.txt). See the upstream tree for component-specific terms. |
| [FreeRTOS](https://github.com/espressif/esp-idf/tree/v4.4.7/components/freertos) | Base and rover, task scheduling | [FreeRTOS notice](licenses/FreeRTOS.txt) |
| [lwIP](https://github.com/espressif/esp-idf/tree/v4.4.7/components/lwip) | Base and rover, networking | [lwIP notice](licenses/lwIP.txt) |

## Survey guide and validation

The [OPUS landing page](survey/08-noaa-landing.png) and [upload form](survey/09-noaa-upload.png) are screenshots of the [NOAA National Geodetic Survey website](https://www.ngs.noaa.gov/OPUS/). NOAA operates OPUS independently of this project.

The [converter validation tools and sample data](../README.md#credits) were used for testing. The firmware and browser converter run without them.
