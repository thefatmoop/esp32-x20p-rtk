#pragma once

#include <Arduino.h>

// This project targets a classic ESP32 DevKit and an SX1276-class 915 MHz
// module using RadioHead's RH_RF95 driver.
namespace appcfg
{
constexpr uint32_t kConsoleBaud = 115200;

// ZED-X20P UART1. X20P TX goes to ESP32 RX; X20P RX goes to ESP32 TX.
constexpr int8_t kGnssRxPin = 16;
constexpr int8_t kGnssTxPin = 17;
constexpr uint32_t kGnssFactoryBaud = 38400;
constexpr uint32_t kGnssRunBaud = 115200;
constexpr uint32_t kGnssCaptureBaud = 230400;
constexpr size_t kGnssRxBufferBytes = 8192;
constexpr size_t kGnssTxBufferBytes = 2048;

// Set false to run only the base GNSS survey/dashboard without touching SPI.
constexpr bool kBaseLoRaEnabled = true;

// WEMOS D1 MINI ESP32 built-in LED is on GPIO2. The requested pulse polarity
// is active-high, so the idle output is LOW.
constexpr uint8_t kBaseActivityLedPin = 2;
constexpr uint32_t kBaseActivityLedPulseMs = 20;
constexpr uint8_t kRoverActivityLedPin = 2;
constexpr uint32_t kRoverActivityLedPulseMs = 20;

// Rover navigation and USB NMEA rate. A 100 ms measurement period with one
// navigation solution per measurement produces 10 Hz GGA/RMC output.
constexpr uint16_t kRoverMeasurementPeriodMs = 100;
constexpr uint8_t kRoverDiagnosticsRateEpochs = 50; // about 5 s at 10 Hz
constexpr uint8_t kRoverSignalRateEpochs = 10;      // about 1 s at 10 Hz

// Classic ESP32 VSPI plus the reset and DIO0 lines shown in the wiring sketch.
// SX1276/RH_RF95 uses DIO0 for its interrupt and has no BUSY signal.
constexpr uint8_t kLoRaSckPin = 18;
constexpr uint8_t kLoRaMisoPin = 19;
constexpr uint8_t kLoRaMosiPin = 23;
constexpr uint8_t kLoRaNssPin = 5;
constexpr uint8_t kLoRaResetPin = 26;
constexpr uint8_t kLoRaDio0Pin = 27;

// Fixed center frequency for both ends of the correction link. Confirm that
// this frequency and power are authorized for the deployment location.
// false selects PA_BOOST, which is used by common SX1276/RFM95 modules.
constexpr float kLoRaFrequencyMHz = 927.0F;
constexpr int8_t kLoRaTxPowerDbm = 20;
constexpr bool kLoRaUseRfo = false;

// Maximum practical SX1276 LoRa data rate while retaining explicit headers,
// CRC, and SF7 processing gain. Both radios must match these parameters.
constexpr long kLoRaSignalBandwidthHz = 250000L;
constexpr uint8_t kLoRaSpreadingFactor = 7;
constexpr uint8_t kLoRaCodingRateDenominator = 5;
constexpr uint8_t kLoRaSyncWord = 0x2D;
constexpr const char *kLoRaModeLabel = "SF7 / 250 kHz / CR 4:5 / sync 0x2D";
constexpr uint32_t kLoRaInterPacketGuardMs = 1;

// Survey-in accepts the accuracy goal after the minimum duration. If it has
// not converged by five minutes, the firmware locks the latest usable mean
// ECEF position in volatile fixed-base mode so RTCM generation can begin.
constexpr uint32_t kSurveyMinSeconds = 120;
constexpr uint32_t kSurveyMaxSeconds = 300;
constexpr float kSurveyAccuracyLimitM = 2.0F;

// Large satellite/signal diagnostic messages are emitted every five epochs
// (five seconds at the configured 1 Hz navigation rate).
constexpr uint8_t kDiagnosticsRateEpochs = 5;

constexpr char kBaseAccessPointSsid[] = "RTK-BASE";
// ESP32 WPA2 SoftAP passphrases must contain at least eight characters.
constexpr char kBaseAccessPointPassword[] = "x20p-base-setup";
constexpr char kRoverAccessPointSsid[] = "RTK-ROVER";
constexpr char kRoverAccessPointPassword[] = "x20p-rover-setup";
constexpr char kAccessPointPassword[] = "x20p-link-setup"; // fallback for other roles
constexpr uint8_t kAccessPointChannel = 6;
constexpr uint8_t kAccessPointMaxClients = 4;

constexpr uint32_t kGnssRetryMs = 5000;
constexpr uint32_t kGnssFirstNavigationTimeoutMs = 10000;
constexpr uint32_t kGnssNavigationStaleMs = 7000;
constexpr uint8_t kGnssSilentRetriesBeforeReset = 2;
constexpr uint32_t kGnssResetRecoveryMs = 2000;
constexpr uint32_t kStatsPrintMs = 5000;
constexpr uint32_t kReassemblyTimeoutMs = 2500;
} // namespace appcfg
