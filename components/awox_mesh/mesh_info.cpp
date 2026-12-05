#include "mesh_info.h"

#include <cstdio>

namespace esphome {
namespace awox_mesh {

// Product, 0x10, four address bytes, three version bytes, mesh id (measured)
static constexpr size_t LONG_ADVERT_WITH_FIRMWARE = 11;
static constexpr size_t LONG_ADVERT_WITH_HARDWARE = 18;
static constexpr uint8_t ADVERT_MARK = 0x10;

bool asked_again(Info info) {
  return info == Info::COLOR_DURATION || info == Info::FADE_DURATION || info == Info::CLOCK || info == Info::SCHEDULES;
}

std::string advertised_firmware(const uint8_t *data, size_t size) {
  if (size < LONG_ADVERT_WITH_FIRMWARE || data[1] != ADVERT_MARK)
    return "";
  char text[16];
  snprintf(text, sizeof(text), "%u.%u.%u", data[6], data[7], data[8]);
  return text;
}

std::string advertised_hardware(const uint8_t *data, size_t size) {
  if (size < LONG_ADVERT_WITH_HARDWARE || data[1] != ADVERT_MARK || (data[16] == 0 && data[17] == 0))
    return "";
  char text[12];
  snprintf(text, sizeof(text), "%u.%u", data[16], data[17]);
  return text;
}

std::string model_of_product(int product_id) {
  switch (product_id) {
    case 0x25:
      return "EPanel_300";
    case 0x26:
      return "EPanel_600";
    case 0x30:
      return "EPanel_120";
    case 0x57:
      return "EPanel_450";
    case 0x7E:
      return "EPanel-120-10";
    default:
      return "";
  }
}

// Types of a stored schedule, and the slot numbers the app asks for
static constexpr uint8_t TYPE_EMPTY = 0, TYPE_NIGHTLIGHT = 1, TYPE_DAWN = 2, TYPE_TIMER = 3, TYPE_PRESENCE = 6;
static constexpr uint8_t SUB_SCHEDULE = 0x07, SUB_PRESENCE = 0x08;

bool decode_schedule(const uint8_t *data, size_t size, ScheduleSlot &slot, std::string &text) {
  if (size < 5 || (data[0] != SUB_SCHEDULE && data[0] != SUB_PRESENCE))
    return false;
  const uint8_t type = data[1] & 0x07;
  const uint8_t number = data[1] >> 3;
  if (data[0] == SUB_PRESENCE) {
    slot = ScheduleSlot::PRESENCE;
  } else if (number == 0) {
    slot = ScheduleSlot::TIMER;
  } else if (number == 8) {
    slot = ScheduleSlot::NIGHTLIGHT;
  } else if (number == 1) {
    slot = ScheduleSlot::DAWN;
  } else if (number == 15) {
    slot = ScheduleSlot::PROGRAM;
  } else {
    return false;
  }
  if (type == TYPE_EMPTY) {
    text = "none";
    return true;
  }
  if (type != TYPE_NIGHTLIGHT && type != TYPE_DAWN && type != TYPE_TIMER && type != TYPE_PRESENCE)
    return false;
  // The timer says whether it is active in another bit than the others
  const bool on = type == TYPE_TIMER ? (data[2] & 0x04) == 0 : (data[2] & 0x80) == 0;
  text = on ? "on" : "off";
  if (type == TYPE_NIGHTLIGHT || type == TYPE_DAWN) {
    const int hour = (data[3] >> 1) & 0x1f;
    const int minute = ((data[3] >> 6) & 0x03) + ((data[4] & 0x0f) << 2);
    char time[8];
    snprintf(time, sizeof(time), " %02d:%02d", hour, minute);
    text += time;
  }
  return true;
}

std::string format_schedules(const std::string (&slots)[SCHEDULE_SLOTS]) {
  static const char *const NAMES[SCHEDULE_SLOTS] = {"timer", "nightlight", "dawn", "program", "presence"};
  std::string line;
  for (size_t i = 0; i < SCHEDULE_SLOTS; i++) {
    if (slots[i].empty())
      continue;
    if (!line.empty())
      line += ", ";
    line += std::string(NAMES[i]) + " " + slots[i];
  }
  return line;
}

std::string format_clock(int year, int month, int day, int hour, int minute, int second) {
  char text[32];
  snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d:%02d", year, month, day, hour, minute, second);
  return text;
}

std::string format_groups(const uint8_t *groups, size_t count) {
  if (count == 0)
    return "none";
  std::string text;
  for (size_t i = 0; i < count; i++) {
    if (i > 0)
      text += ", ";
    text += std::to_string(groups[i]);
  }
  return text;
}

std::string format_hex(const uint8_t *data, size_t size) {
  std::string text;
  for (size_t i = 0; i < size; i++) {
    char byte[4];
    snprintf(byte, sizeof(byte), i == 0 ? "%02X" : " %02X", data[i]);
    text += byte;
  }
  return text;
}

std::string format_product(int product_id) {
  char text[12];
  snprintf(text, sizeof(text), "0x%02X", product_id);
  return text;
}

}  // namespace awox_mesh
}  // namespace esphome
