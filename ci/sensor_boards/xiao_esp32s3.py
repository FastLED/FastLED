"""Seeed XIAO ESP32-S3. See the sensor-discovery-xiao-esp32s3 skill."""

# Seeed Arduino variant pins_arduino.h. D3 is occupied in this installation.
PINS = {f"D{i}": gpio for i, gpio in enumerate((1, 2, 3, 4, 5, 6, 43, 44, 7, 8, 9))}
EXCLUDED = {"D2": "strap", "D3": "LED output", "D6": "UART", "D7": "UART"}
INPUTS = {gpio for label, gpio in PINS.items() if label not in EXCLUDED}
