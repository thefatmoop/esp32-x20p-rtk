# From power-up to an OPUS submission

NOAA compares your stationary recording with reference-station observations and emails a coordinate and quality report. With a permanent base, you can save the reviewed antenna position and reuse it at each restart. For relative work, the base’s built-in survey-in can also start the RTK link. The [base and rover guide](../README.md) explains both approaches, including a mower that aligns its local map to a tree.

These full-screen examples show the firmware with saved session data and the NOAA upload form. The six-minute bench capture demonstrates the controls. For a production OPUS Static occupation, plan for 2–48 hours with the antenna stationary. [NOAA OPUS](https://www.ngs.noaa.gov/OPUS/)

## 1. Power up the base

Join **RTK-BASE** using the release setup password **x20p-base-setup**. Open `http://192.168.4.1/`. The receiver begins its configured positioning mode.

![Power up the base](survey/01-power-up.png)

## 2. Open the survey page

Scroll to **OPUS survey recording** and select **Open survey page**.

![Open the survey page](survey/02-open-survey.png)

## 3. Check readiness

Wait for **SD card ready** and **GNSS date and time are ready**.

![Check readiness](survey/03-survey-readiness.png)

## 4. Start recording

For the pictured SparkFun SPK6618H, the survey page defaults to NGS antenna model `SFESPK6618H` and radome `NONE`. If you use another antenna, enter its model and radome. Measure the vertical height from the survey mark to the antenna reference point, enter that height in meters, choose the duration, and select **Start recording**.

![Start recording](survey/04-start-recording.png)

## 5. Confirm capture

Look for **Recording to SD card** and increasing **RAWX epochs** and saved bytes. The ESP32 keeps recording if you close the browser.

![Confirm capture](survey/05-recording-active.png)

## 6. Download the recording

When the timer finishes, or after **Finish recording**, select **Download raw UBX** and **Download diagnostics** for the completed session.

Review the capture warnings and diagnostic JSON for observation gaps, dropped or damaged frames, and storage errors. Keep the JSON with the UBX so you can assess the recording’s quality during conversion.

![Download the recording](survey/06-download-recording.png)

## 7. Convert UBX to RINEX in your browser

On the same page, select the downloaded UBX and matching JSON. The JSON restores antenna details. For the production workflow, use **RINEX 2.11** and **30 seconds**, then **Download RINEX 2.11**. Conversion runs on your device using the JavaScript served by the ESP32.

This export automatically aligns observation timestamps to whole GPS seconds and adjusts code measurements (pseudoranges) and carrier phase by the corresponding clock offset. It then exports the selected observation interval. The successful production submissions used these coordinated time, code, and phase adjustments. **10-second exports also produced successful solutions** from the same recording. Use 30 seconds as the default to keep the upload smaller.

Before uploading, review the converter’s observation span, GPS L1/L2 observations, and warnings about gaps or recovered data. Select **Download conversion report** and check that `outputStats.dualEpochs` shows exported epochs with usable full-cycle GPS L1/L2 pairs. Assess these alongside the capture diagnostics and the full observation span. Keep the UBX, capture diagnostics, and conversion report together.

![Convert UBX to RINEX in your browser](survey/07-convert-rinex.png)

## 8. Open NOAA OPUS

Switch to an internet connection and open [production OPUS](https://www.ngs.noaa.gov/OPUS/).

![Open NOAA OPUS](survey/08-noaa-landing.png)

## 9. Submit the observation file

Choose the converted RINEX file. For the antenna used here, select **SFESPK6618H NONE**, matching the survey page. Enter the measured antenna reference-point height in meters and the email address where you want the result.

Select **Upload to Static**. Our validated workflow used a stationary recording exceeding two hours and produced a production OPUS Static solution. Rapid-Static remains unvalidated for this project.

The screenshot shows the correct antenna selection. Supply your own RINEX file, measured height, and email address.

![NOAA upload form with SFESPK6618H NONE selected and Upload to Static visible](survey/09-noaa-upload.png)

## 10. Review the emailed result

The upload confirmation means NOAA received the file. Wait for the processing email and check whether it contains a solution or a rejection. Read any alerts and warnings, then review the antenna model and height, observation span, observations used, fixed ambiguities, overall RMS, and coordinate spread. Check the reported reference frame and epoch before saving a base coordinate. Resolve a rejection or questionable quality indicators before using the result. [NOAA’s guidance on solution quality](https://www.ngs.noaa.gov/OPUS/about.jsp#accuracy)
