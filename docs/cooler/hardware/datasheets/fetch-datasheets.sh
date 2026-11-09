#!/usr/bin/env bash
# Download datasheets for the Waveshare ESP32-P4-WIFI6-Touch-LCD-4C for offline reference.
# These are several MB each and are gitignored (*.pdf).
# Note: Waveshare names the schematic and demo files "XC" (shared by the 3.4C and 4C boards).
set -euo pipefail
cd "$(dirname "$0")"

fetch() {
    local url=$1 out=$2
    if [ -f "$out" ]; then
        echo "have    $out"
    else
        echo "fetch   $out"
        curl -fsSL --retry 3 -o "$out" "$url" || echo "FAILED  $out ($url)"
    fi
}

fetch https://files.waveshare.com/wiki/ESP32-P4-WIFI6-Touch-LCD-XC/ESP32-P4-WIFI6-Touch-LCD-XC-Schematic.pdf \
      ESP32-P4-WIFI6-Touch-LCD-XC-Schematic.pdf
fetch https://files.waveshare.com/wiki/common/Esp32-p4_datasheet_en.pdf \
      ESP32-P4-datasheet-v0.5.pdf
fetch https://files.waveshare.com/wiki/common/Esp32-p4_technical_reference_manual_en.pdf \
      ESP32-P4-TRM.pdf
fetch https://documentation.espressif.com/esp32-p4_datasheet_en.pdf \
      ESP32-P4-datasheet-latest.pdf
fetch https://files.waveshare.com/wiki/common/ES8311.DS.pdf \
      ES8311.pdf

echo
echo "The schematic is the one that matters: page 1 has the J8 40-pin header and the display block."
echo "No public JD9365 or GT911 datasheet is fetched: the panel init sequence is in demo-extract/."
echo "Demo zip (118 MB, not fetched here): https://files.waveshare.com/wiki/ESP32-P4-WIFI6-Touch-LCD-XC/ESP32-P4-WIFI6-Touch-LCD-XC-Demo.zip"
