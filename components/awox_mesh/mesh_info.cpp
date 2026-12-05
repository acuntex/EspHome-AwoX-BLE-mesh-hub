#include "mesh_info.h"

#include <cstdio>

namespace esphome {
namespace awox_mesh {

// Product, 0x10, four address bytes, three version bytes, mesh id (measured)
static constexpr size_t LONG_ADVERT_WITH_FIRMWARE = 11;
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
