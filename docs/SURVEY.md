# From power-up to an OPUS submission

NOAA [OPUS](https://www.ngs.noaa.gov/OPUS/about.jsp#accuracy) processes your stationary GNSS recording against reference-station observations and emails a position and quality report. A reviewed survey gives the base a repeatable position, helping rover coordinates agree across sessions and with other bases and maps in the same reference frame. The [base and rover guide](../README.md) also explains when built-in survey-in is enough, including a mower that aligns its local map to a tree.

Recording, download, and UBX-to-RINEX conversion all work offline through the base’s webpage. Once recording starts, the ESP32 saves observations to its SD card without a computer or phone connected. Only the submission to NOAA needs internet access. LoRa corrections pause during recording and resume after the receiver returns to base mode.

These full-screen examples show the firmware with saved session data and the NOAA upload form. **The six-minute bench capture only demonstrates the controls.** For production OPUS Static, collect 2–48 hours of stationary observations. Choose a duration comfortably over two hours so receiver startup or gaps do not leave the usable recording too short. [NOAA OPUS](https://www.ngs.noaa.gov/OPUS/)

## 1. Power up the base

Secure the antenna where it can remain stationary with a clear view of the sky, insert the survey SD card, and power the base. Join **RTK-BASE** using the release setup password **x20p-base-setup**, then open [the base dashboard](http://192.168.4.1/). The receiver starts in its configured position mode.

![Power up the base](survey/01-power-up.png)

## 2. Open the survey page

Scroll to **OPUS survey recording** and select **Open survey page**.

![Open the survey page](survey/02-open-survey.png)

## 3. Check readiness

Wait for **SD card ready** and **GNSS date and time are ready**. Check that the card has room for the session. Use a dedicated card and back up recordings you want to keep. The firmware may automatically format a detected card that is full, unformatted, or unusable while idle, erasing its files.

![Check readiness](survey/03-survey-readiness.png)

## 4. Start recording

For the pictured SparkFun SPK6618H, the survey page defaults to NGS antenna model `SFESPK6618H` and radome `NONE`. If you use another antenna, enter its NGS model and radome code.

Measure the vertical distance from the survey mark to the antenna reference point (ARP) and enter it in **ARP height above mark (meters)**. For example, enter **1.500** if the ARP sits 1.500 m above the mark. The **0.000 m** example below gives a solution at the ARP itself. Use the same model and height when submitting to OPUS.

Set **Automatically finish after (hours)** to your intended recording duration, then select **Start recording**.

![Start recording](survey/04-start-recording.png)

## 5. Confirm capture

Look for **Recording to SD card** and increasing **RAWX epochs** and saved bytes. These show that data is arriving. Review any capture warnings as well.

You can now close the browser, disconnect Wi-Fi, or turn off your computer. Keep the base powered and the antenna stationary. The ESP32 stops recording automatically after the selected duration.

![Confirm capture](survey/05-recording-active.png)

## 6. Download the recording

Reconnect to **RTK-BASE** and reopen the survey page. Wait for recording to finish automatically, or select **Finish recording** to stop early. Once the session is complete, select **Download raw UBX** and **Download diagnostics** for that session.

Review the capture warnings and diagnostic JSON for observation gaps, dropped or damaged frames, and storage errors. Keep the JSON with the UBX so you can assess the recording’s quality during conversion.

![Download the recording](survey/06-download-recording.png)

## 7. Convert UBX to RINEX in your browser

Under **Convert a completed recording**, select the downloaded UBX and its matching diagnostic JSON. The JSON is optional but restores the session’s antenna details. Confirm the model and height before exporting. For the validated production workflow, choose **RINEX 2.11** and **30 seconds**, then select **Download RINEX 2.11**. The default download is a compressed RINEX file (`.gz`), which production OPUS accepts.

Conversion runs entirely in your browser using the page served by the ESP32. Selecting the UBX for conversion does not upload it to the ESP32 or NOAA.

At the 10-second and 30-second settings, the RINEX 2.11 export automatically aligns observation timestamps to whole GPS seconds and adjusts code measurements (pseudoranges) and carrier phase by the corresponding clock offset. These coordinated adjustments were part of the successful production submissions. **10-second exports also produced successful solutions** from the same recording. Use 30 seconds as the default to keep the upload smaller.

Before uploading, review the converter’s observation span, GPS L1/L2 observations, and warnings about gaps or recovered data. Select **Download conversion report** and inspect `outputStats.dualEpochs`, the count of exported measurement epochs with usable full-cycle GPS L1/L2 pairs. A nonzero count alone does not establish a good survey. Review it alongside the observation span, gaps, and capture diagnostics. Keep the UBX, RINEX, capture diagnostics, and conversion report together.

![Convert UBX to RINEX in your browser](survey/07-convert-rinex.png)

## 8. Open NOAA OPUS

Once the RINEX file and reports are saved on your device, switch to an internet connection and open [production OPUS](https://www.ngs.noaa.gov/OPUS/). This guide follows the validated production workflow. The [README](../README.md) describes the separate RINEX 3.04 export for OPUS beta testing.

![Open NOAA OPUS](survey/08-noaa-landing.png)

## 9. Submit the observation file

Choose the converted RINEX file, including its `.gz` extension if you used the default compressed download. For the antenna used here, select **SFESPK6618H NONE**, matching the survey page. Enter the same measured ARP height in meters and the email address where you want the result.

Select **Upload to Static**. This project’s validated workflow used a stationary recording longer than two hours and produced a production OPUS Static solution. Rapid-Static has not been validated for this project.

The screenshot shows the antenna selection for the pictured hardware. Supply your own RINEX file, measured height, and email address.

![NOAA upload form with SFESPK6618H NONE selected and Upload to Static visible](survey/09-noaa-upload.png)

## 10. Review the emailed result

The upload confirmation means NOAA received the file. Wait for the processing email and check whether it contains a solution or a rejection. Read any alerts and warnings, then review the antenna model and height, observation span, percentage of observations used, percentage of ambiguities fixed, overall RMS, and coordinate spread. Check the reported reference frame and epoch before using the coordinates. Investigate any rejection or questionable quality indicators. [NOAA’s guidance on solution quality](https://www.ngs.noaa.gov/OPUS/about.jsp#accuracy)

## 11. Save the antenna position

Reconnect to the base dashboard, open **Base antenna position**, and choose **Specified antenna position**. The base needs the coordinates of the antenna reference point (ARP). Use one reference frame throughout. For a standard GNSS/ITRF setup, use the **ITRF2020** column of the OPUS report.

Choose **Latitude / longitude / height**. For an antenna centered over the mark, enter the reported latitude and longitude in decimal degrees. Use negative values for west longitude and south latitude. Calculate **ARP ellipsoid height (m)** using the antenna height you entered in OPUS.

| Antenna height entered in OPUS | What the reported `EL HGT` describes | Value to save on the base |
|---|---|---|
| 1.500 m | The mark below the antenna | 150.000 m + 1.500 m = **151.500 m** |
| 0.000 m | The ARP itself | Use `EL HGT` unchanged, **151.500 m** for the same example |

Use **EL HGT** (ellipsoid height). **ORTHO HGT** uses a different vertical reference. If you choose **ECEF X / Y / Z**, enter only coordinates that already describe the ARP. Never add the measured antenna height directly to ECEF Z.

The screen below shows example coordinates. Enter your own survey results and estimated accuracy, then select **Save and use antenna position**. The base will reuse the saved coordinates on restart. If you move the antenna or change its mounting height, [update the position for the new setup](../README.md#why-survey-a-stationary-base-with-opus).

![Base antenna position form with the calculated ARP ellipsoid height of 151.500 m](survey/11-save-position.png)
