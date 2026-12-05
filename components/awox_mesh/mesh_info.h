// What a device tells about itself, as text. No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace esphome {
namespace awox_mesh {

// The diagnostic texts of a device, in the order of DIAGNOSTICS in __init__.py
enum class Info : uint8_t {
  FIRMWARE,
  HARDWARE,
  MODEL,
  MANUFACTURER,
  PRODUCT,
  MAC,
  GROUPS,
  COLOR_DURATION,
  FADE_DURATION,
  CLOCK,
  SCHEDULES,
  COUNT,
};
static constexpr size_t INFO_COUNT = static_cast<size_t>(Info::COUNT);

// Whether this can change and is asked for again every hour
bool asked_again(Info info);

// Firmware version in the long advertisement (manufacturer data of company 0x0160, without the company id), as a
// passive scan does not get it. Empty when the data is not that form.
std::string advertised_firmware(const uint8_t *data, size_t size);

// Hardware version in the long advertisement, empty when the data is not that form or says nothing
std::string advertised_hardware(const uint8_t *data, size_t size);

// The model name the app has for a product, empty for one it is not known here
std::string model_of_product(int product_id);

// The slots the app asks for
enum class ScheduleSlot : uint8_t { TIMER, NIGHTLIGHT, DAWN, PROGRAM, PRESENCE, COUNT };
static constexpr size_t SCHEDULE_SLOTS = static_cast<size_t>(ScheduleSlot::COUNT);

// `data` is a schedule reply from its sub type (07 or 08) on, at least 5 bytes. `slot` says which one it answers and
// `text` what is stored there: "none", "off" or "on", with the time where there is one. False for anything else.
bool decode_schedule(const uint8_t *data, size_t size, ScheduleSlot &slot, std::string &text);

// All slots in one line, those not answered left out
std::string format_schedules(const std::string (&slots)[SCHEDULE_SLOTS]);

std::string format_clock(int year, int month, int day, int hour, int minute, int second);
std::string format_groups(const uint8_t *groups, size_t count);
std::string format_hex(const uint8_t *data, size_t size);
std::string format_product(int product_id);

}  // namespace awox_mesh
}  // namespace esphome
