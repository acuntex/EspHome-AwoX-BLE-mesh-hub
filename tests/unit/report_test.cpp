#include <array>
#include <cstdint>
#include "check.h"
#include "mesh_report.h"

using esphome::awox_mesh::decode_report;
using esphome::awox_mesh::Report;
using esphome::awox_mesh::ReportKind;

using Packet = std::array<uint8_t, 20>;

// Source id in bytes 3 and 4, command in byte 7, data from byte 10
static Packet packet(uint8_t command, uint16_t source, std::initializer_list<uint8_t> data) {
  Packet p{};
  p[3] = source & 0xff;
  p[4] = source >> 8;
  p[7] = command;
  int i = 10;
  for (uint8_t byte : data)
    p[i++] = byte;
  return p;
}

static Report decode(const Packet &p) { return decode_report(p.data(), p.size()); }

static void test_online_status() {
  // id low, online, mode (on, color, loop, candle), white, temperature, color brightness, RGB, id high
  const Report r = decode(packet(0xDC, 0, {0x34, 0x81, 0x17, 0x7F, 0x80, 0x64, 0xFF, 0x00, 0x90, 0x12}));
  CHECK(r.kind == ReportKind::ONLINE_STATUS);
  CHECK(r.mesh_id == 0x1234);
  CHECK(r.online);
  CHECK(r.mode == 0x17);
  CHECK(r.values.state && r.values.color_mode && r.values.sequence_mode && r.values.candle_mode);
  CHECK(r.values.white_brightness == 0x7F);
  CHECK(r.values.temperature == 0x80);
  CHECK(r.values.color_brightness == 0x64);
  CHECK(r.values.red == 0xFF && r.values.green == 0x00 && r.values.blue == 0x90);
}

// Each flag on its own, so swapped bit masks show
static void test_mode_bits() {
  const struct {
    uint8_t mode;
    bool state, color_mode, sequence_mode, candle_mode;
  } cases[] = {{0x01, true, false, false, false},
               {0x02, false, true, false, false},
               {0x04, false, false, true, false},
               {0x10, false, false, false, true}};
  for (const auto &c : cases) {
    const Report r = decode(packet(0xDB, 1, {c.mode}));
    CHECK(r.values.state == c.state);
    CHECK(r.values.color_mode == c.color_mode);
    CHECK(r.values.sequence_mode == c.sequence_mode);
    CHECK(r.values.candle_mode == c.candle_mode);
  }
}

static void test_online_status_offline() {
  const Report r = decode(packet(0xDC, 0, {0x05, 0x00, 0x00}));
  CHECK(r.kind == ReportKind::ONLINE_STATUS);
  CHECK(r.mesh_id == 5);
  CHECK(!r.online);
  CHECK(!r.values.state);
}

static void test_status_reply() {
  const Report r = decode(packet(0xDB, 0x8123, {0x03, 0x10, 0x20, 0x30, 0x40, 0x50, 0xF0}));
  CHECK(r.kind == ReportKind::STATUS);
  CHECK(r.mesh_id == 0x8123);
  CHECK(r.online);
  CHECK(r.values.state && r.values.color_mode && !r.values.sequence_mode && !r.values.candle_mode);
  CHECK(r.values.white_brightness == 0x10 && r.values.temperature == 0x20 && r.values.color_brightness == 0x30);
  CHECK(r.values.red == 0x40 && r.values.green == 0x50 && r.values.blue == 0xF0);
}

static void test_power_measurement() {
  const Report r = decode(packet(0xD8, 7, {0x13, 0xFC, 0x08, 0xE8, 0x03}));
  CHECK(r.kind == ReportKind::POWER);
  CHECK(r.mesh_id == 7);
  CHECK(r.voltage_raw == 2300);
  CHECK(r.power_raw == 1000);
}

static void test_mac() {
  const Report r = decode(packet(0xD8, 7, {0x00, 0x11, 0x57, 0xA1, 0xB2, 0xC3, 0xD4}));
  CHECK(r.kind == ReportKind::MAC);
  CHECK(r.product_id == 0x57);
  // The four bytes after A4:C1, in address order
  CHECK(r.mac[0] == 0xD4 && r.mac[1] == 0xC3 && r.mac[2] == 0xB2 && r.mac[3] == 0xA1);
}

static void test_device_info() {
  const Report r = decode(packet(0xEB, 9, {0x10, 0x25, 0xA1, 0xB2, 0xC3, 0xD4}));
  CHECK(r.kind == ReportKind::DEVICE_INFO);
  CHECK(r.mesh_id == 9);
  CHECK(r.product_id == 0x25);
  CHECK(r.mac[0] == 0xD4 && r.mac[1] == 0xC3 && r.mac[2] == 0xB2 && r.mac[3] == 0xA1);
}

static void test_groups() {
  const Report r = decode(packet(0xD4, 3, {1, 2, 0, 0xFF, 9}));
  CHECK(r.kind == ReportKind::GROUPS);
  CHECK(r.group_count == 3);
  CHECK(r.groups[0] == 1 && r.groups[1] == 2 && r.groups[2] == 0);
}

// A device has 8 group slots, the two bytes after them are not groups
static void test_all_group_slots_used() {
  const Report r = decode(packet(0xD4, 3, {1, 2, 3, 4, 5, 6, 7, 8, 0, 0}));
  CHECK(r.group_count == 8);
  CHECK(r.groups[7] == 8);
}

static void test_unknown() {
  CHECK(decode(packet(0xD0, 3, {1})).kind == ReportKind::UNKNOWN);
  CHECK(decode(packet(0xD8, 3, {0x1C})).kind == ReportKind::UNKNOWN);
  CHECK(decode(packet(0xEB, 3, {0x02})).kind == ReportKind::UNKNOWN);
  CHECK(decode(packet(0xD0, 0x0102, {})).mesh_id == 0x0102);
}

static void test_short_packet() {
  const Packet p = packet(0xDB, 3, {1});
  CHECK(decode_report(p.data(), 19).kind == ReportKind::UNKNOWN);
  CHECK(decode_report(p.data(), 0).kind == ReportKind::UNKNOWN);
  CHECK(decode_report(p.data(), 0).mesh_id == 0);
}

void run_report_tests() {
  test_online_status();
  test_online_status_offline();
  test_mode_bits();
  test_status_reply();
  test_power_measurement();
  test_mac();
  test_device_info();
  test_groups();
  test_all_group_slots_used();
  test_unknown();
  test_short_packet();
}
