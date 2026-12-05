// Decoding of mesh reports. No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace awox_mesh {

// Slots a device has for the groups it belongs to
static constexpr size_t GROUP_SLOTS = 8;

enum class ReportKind {
  ONLINE_STATUS,  // state of any device, sent by the mesh on changes
  STATUS,         // reply to a status request
  POWER,          // power measurement of a plug
  MAC,            // address and product of a device, reply of the user data query
  DEVICE_INFO,    // address and product of a device
  GROUPS,         // groups a device belongs to
  COLOR_DURATION,  // of the color loop
  FADE_DURATION,
  SCHEDULES,  // one stored schedule, see decode_schedule()
  CLOCK,      // the device's own time
  UNKNOWN,
};

struct ReportValues {
  bool state = false;
  bool color_mode = false;
  bool sequence_mode = false;
  bool candle_mode = false;
  uint8_t white_brightness = 0;
  uint8_t temperature = 0;
  uint8_t color_brightness = 0;
  uint8_t red = 0;
  uint8_t green = 0;
  uint8_t blue = 0;
};

// Only the fields of the report's kind are set
struct Report {
  ReportKind kind = ReportKind::UNKNOWN;
  // Device the report is about
  int mesh_id = 0;
  // ONLINE_STATUS and STATUS. An offline report carries arbitrary values.
  bool online = false;
  ReportValues values{};
  uint8_t mode = 0;  // the byte the flags of `values` come from, for logging
  // POWER, in tenths of a volt and a watt
  uint16_t voltage_raw = 0;
  uint16_t power_raw = 0;
  // MAC and DEVICE_INFO: product and the four address bytes after A4:C1
  uint8_t product_id = 0;
  uint8_t mac[4] = {0, 0, 0, 0};
  // COLOR_DURATION and FADE_DURATION
  uint32_t duration = 0;
  // CLOCK
  int year = 0;
  uint8_t month = 0, day = 0, hour = 0, minute = 0, second = 0;
  // SCHEDULES: from the sub type on
  uint8_t raw[5] = {0, 0, 0, 0, 0};
  // GROUPS
  uint8_t groups[GROUP_SLOTS] = {};
  size_t group_count = 0;
};

// `packet` is decrypted. Shorter than a mesh packet of 20 bytes is UNKNOWN.
Report decode_report(const uint8_t *packet, size_t size);

}  // namespace awox_mesh
}  // namespace esphome
