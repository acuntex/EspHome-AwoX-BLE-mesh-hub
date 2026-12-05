#include "mesh_report.h"

namespace esphome {
namespace awox_mesh {

static constexpr size_t PACKET_SIZE = 20;

static constexpr uint8_t COMMAND_ONLINE_STATUS = 0xDC;
static constexpr uint8_t COMMAND_STATUS = 0xDB;
static constexpr uint8_t COMMAND_USER_DATA = 0xD8;
static constexpr uint8_t COMMAND_DEVICE_INFO = 0xEB;
static constexpr uint8_t COMMAND_GROUPS = 0xD4;
static constexpr uint8_t COMMAND_CLOCK = 0xE9;

static constexpr uint8_t USER_DATA_MAC = 0x00;
static constexpr uint8_t USER_DATA_POWER = 0x13;
static constexpr uint8_t USER_DATA_COLOR_DURATION = 0x01;
static constexpr uint8_t USER_DATA_FADE_DURATION = 0x02;
static constexpr uint8_t USER_DATA_SCHEDULES = 0x07;
static constexpr uint8_t USER_DATA_PRESENCE = 0x08;
static constexpr uint8_t DEVICE_INFO_MARKER = 0x10;
static constexpr uint8_t NO_GROUP = 0xFF;

static int word(uint8_t low, uint8_t high) { return low | (high << 8); }

static void decode_mode(uint8_t mode, ReportValues &values) {
  values.state = (mode & 0x01) != 0;
  values.color_mode = (mode & 0x02) != 0;
  values.sequence_mode = (mode & 0x04) != 0;
  values.candle_mode = (mode & 0x10) != 0;
}

// white brightness, temperature, color brightness, red, green, blue
static void decode_values(const uint8_t *data, ReportValues &values) {
  values.white_brightness = data[0];
  values.temperature = data[1];
  values.color_brightness = data[2];
  values.red = data[3];
  values.green = data[4];
  values.blue = data[5];
}

// `reversed` holds the last four address bytes, last one first
static void decode_mac(const uint8_t *reversed, Report &report) {
  for (int i = 0; i < 4; i++)
    report.mac[i] = reversed[3 - i];
}

Report decode_report(const uint8_t *packet, size_t size) {
  Report report;
  if (size < PACKET_SIZE)
    return report;

  // The sender, except in online status reports
  report.mesh_id = word(packet[3], packet[4]);

  switch (packet[7]) {
    case COMMAND_ONLINE_STATUS:
      report.kind = ReportKind::ONLINE_STATUS;
      report.mesh_id = word(packet[10], packet[19]);
      report.online = packet[11] != 0;
      report.mode = packet[12];
      decode_mode(report.mode, report.values);
      decode_values(packet + 13, report.values);
      break;

    case COMMAND_STATUS:
      report.kind = ReportKind::STATUS;
      report.online = true;
      report.mode = packet[10];
      decode_mode(report.mode, report.values);
      decode_values(packet + 11, report.values);
      break;

    case COMMAND_USER_DATA:
      if (packet[10] == USER_DATA_POWER) {
        report.kind = ReportKind::POWER;
        report.voltage_raw = word(packet[11], packet[12]);
        report.power_raw = word(packet[13], packet[14]);
      } else if (packet[10] == USER_DATA_MAC) {
        report.kind = ReportKind::MAC;
        report.product_id = packet[12];
        decode_mac(packet + 13, report);
      } else if (packet[10] == USER_DATA_COLOR_DURATION || packet[10] == USER_DATA_FADE_DURATION) {
        report.kind = packet[10] == USER_DATA_COLOR_DURATION ? ReportKind::COLOR_DURATION : ReportKind::FADE_DURATION;
        report.duration = static_cast<uint32_t>(word(packet[11], packet[12])) |
                          (static_cast<uint32_t>(word(packet[13], packet[14])) << 16);
      } else if (packet[10] == USER_DATA_SCHEDULES || packet[10] == USER_DATA_PRESENCE) {
        report.kind = ReportKind::SCHEDULES;
        for (size_t i = 0; i < sizeof(report.raw); i++)
          report.raw[i] = packet[10 + i];
      }
      break;

    case COMMAND_CLOCK:
      report.kind = ReportKind::CLOCK;
      report.year = word(packet[10], packet[11]);
      report.month = packet[12];
      report.day = packet[13];
      report.hour = packet[14];
      report.minute = packet[15];
      report.second = packet[16];
      break;

    case COMMAND_DEVICE_INFO:
      if (packet[10] == DEVICE_INFO_MARKER) {
        report.kind = ReportKind::DEVICE_INFO;
        report.product_id = packet[11];
        decode_mac(packet + 12, report);
      }
      break;

    case COMMAND_GROUPS:
      report.kind = ReportKind::GROUPS;
      while (report.group_count < GROUP_SLOTS && packet[10 + report.group_count] != NO_GROUP) {
        report.groups[report.group_count] = packet[10 + report.group_count];
        report.group_count++;
      }
      break;

    default:
      break;
  }
  return report;
}

}  // namespace awox_mesh
}  // namespace esphome
