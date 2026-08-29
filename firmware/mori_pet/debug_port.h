#pragma once
#include <Arduino.h>
// LCD DC/CS occupy GPIO43/44, the default UART0 TX/RX pins. Debug output must
// therefore use the ESP32-S3 native USB CDC port, never the UART bridge port.
#if !ARDUINO_USB_CDC_ON_BOOT
#error "Set Arduino Tools -> USB CDC On Boot -> Enabled. UART0 GPIO43/44 is shared with the LCD."
#endif
