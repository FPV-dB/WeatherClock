# Air Sensor (BME680 + ESP32)

**It's just an ESP32 board with a BME680 sensor soldered on: 4 wires, no other parts.** Plug it into any USB charger, flash the sketch below, and it joins your Wi-Fi.

A small indoor air sensor for the Weather Clock. It measures air quality (IAQ), CO2, VOC,
temperature, humidity and pressure, and shows them on its own web page at
**http://airsensor.local**. Weather Clocks on the same Wi-Fi read it by themselves and show it on
the **Indoor air** face, the **Sensor** tab, and (optionally) as "INSIDE 21°" on the Weather,
Matrix and Scene faces.

## Parts

- **ESP32 Dev board** (ESP32-WROOM-32, "ESP32 DevKit"): [Espressif ESP32-DevKitC](https://www.espressif.com/en/products/devkits/esp32-devkitc)
- **BME680 breakout board** (I2C, 3.3 V): [Bosch BME680](https://www.bosch-sensortec.com/products/environmental-sensors/gas-sensors/bme680/)
- 4 short wires and a USB cable for power

## Wiring

Just 4 wires:

![Wiring](wiring.png)

| ESP32   | BME680 |
|---------|--------|
| 3V3     | VCC    |
| GND     | GND    |
| GPIO 21 | SDA    |
| GPIO 22 | SCL    |

Use **3V3, not 5V**. If you wire other pins, the sketch finds them by itself.

<!-- Photo of the soldered board goes here: photos/soldered.jpg -->

## Flashing (Arduino IDE)

1. Tools > Board > Boards Manager: install **esp32 by Espressif Systems**.
2. Tools > Manage Libraries: install **BSEC2 Software Library** by Bosch Sensortec
   ([GitHub](https://github.com/boschsensortec/Bosch-BSEC2-Library)) and, when asked, **BME68x Sensor library**.
3. Open `AirSensor/AirSensor.ino` (keep `panel.h` in the same folder).
4. Optional: type your Wi-Fi name and password into `WIFI_SSID` / `WIFI_PASS` at the top.
   Leave them empty and the sensor opens a hotspot, **AirSensor-Setup**, where you pick your Wi-Fi from your phone.
5. Tools > Board: **ESP32 Dev Module**, pick the port, press Upload
   (hold BOOT if it stays on "Connecting...").
6. Serial Monitor at **115200** shows the pins it found, the readings, and the address of its page.

## Using it

![Sensor page](screens/page-desktop.png)

When the air turns bad, the page says what to do:

<img src="screens/page-stuffy-phone.png" width="300" alt="Sensor page on a phone, stale air">


- Page: **http://airsensor.local** (or the IP shown in Serial Monitor). It gives advice when the air
  isn't good (open a window, fumes, too humid) and keeps 24 hours of charts.
- Air quality calibrates itself: about 5 minutes for a first reading, a few hours to a day for full accuracy.
- The ESP32 warms the sensor a little. Compare with a thermometer and set "Temperature correction" in Settings.
- Weather Clock: open the clock's panel, **Sensor** tab. Leave the address as airsensor.local, or type the sensor's IP.
- API: `/api/data` (live JSON), `/api/history` (24 h JSON), `/api/history.csv`.

## Changing the page

Edit `panel-source/panel.html`, then run
`python3 make_panel_h.py panel.html ../AirSensor/panel.h`. Opening `panel.html` straight from disk shows demo numbers.

## Security

The sensor only talks on your home Wi-Fi; nothing is reachable from the internet.
