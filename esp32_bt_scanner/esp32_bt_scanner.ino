/*
 * ============================================================================
 *  ESP32 : BLUETOOTH CLASSIC SCANNER  (find your speaker's NAME and MAC)
 * ============================================================================
 *
 *  You don't know your speaker's Bluetooth name and its pairing button is
 *  broken. This sketch does an "inquiry scan" and lists every discoverable
 *  Bluetooth Classic device nearby - name, MAC address, and signal strength.
 *  Your speaker will show up here as long as it is powered on and NOT already
 *  connected to your phone (a free, idle speaker is normally discoverable on
 *  its own - no button press needed).
 *
 *  Use the result to:
 *    - identify your speaker (strongest RSSI / a name that looks like a speaker)
 *    - copy its MAC address into the auto-connect sketches if you want to lock
 *      onto that exact device.
 *
 *  BOARD: classic ESP32 (WROOM/WROVER). S2/S3/C3/C6/H2 = BLE-only, won't work.
 *  No extra library needed - BluetoothSerial ships with the ESP32 Arduino core.
 *
 *  TIP: if your speaker does NOT appear, it's probably still connected to your
 *  phone. Turn the phone's Bluetooth off (or walk away with it) and reset the
 *  ESP32 to scan again.
 * ============================================================================
 */

#include "BluetoothSerial.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled! Select a classic ESP32 board.
#endif

BluetoothSerial SerialBT;

static const int SCAN_SECONDS = 10;

// Class-of-Device major class 0x04 = Audio/Video (speakers, headphones).
static bool isAudioDevice(uint32_t cod) {
  return ((cod >> 8) & 0x1F) == 0x04;
}

void scanOnce() {
  Serial.printf("\nScanning for %d seconds...\n", SCAN_SECONDS);
  BTScanResults *results = SerialBT.discover(SCAN_SECONDS * 1000);

  if (!results || results->getCount() == 0) {
    Serial.println("No devices found. Is the speaker ON and NOT connected to");
    Serial.println("your phone? Turn the phone's Bluetooth off and try again.");
    return;
  }

  Serial.printf("Found %d device(s):\n", results->getCount());
  Serial.println("  NAME                           MAC ADDRESS         RSSI  AUDIO?");
  Serial.println("  ------------------------------ ------------------- ----  ------");
  for (int i = 0; i < results->getCount(); i++) {
    BTAdvertisedDevice *d = results->getDevice(i);
    String name = d->getName().length() ? String(d->getName().c_str()) : String("(no name)");
    Serial.printf("  %-30s %-19s %4d  %s\n",
                  name.c_str(),
                  d->getAddress().toString().c_str(),
                  d->getRSSI(),
                  isAudioDevice(d->getCOD()) ? "<< SPEAKER" : "");
  }
  Serial.println("\nYour speaker is most likely the line marked \"<< SPEAKER\"");
  Serial.println("(or the strongest RSSI). Copy its NAME or MAC for the player.");
}

void setup() {
  Serial.begin(115200);
  delay(300);
  // true = master/central mode, required to scan for other devices.
  SerialBT.begin("ESP32-Scanner", true);
  Serial.println("ESP32 Bluetooth Classic scanner ready.");
  scanOnce();
}

void loop() {
  // Re-scan every 15 s so you can move the speaker / retry.
  delay(15000);
  scanOnce();
}
