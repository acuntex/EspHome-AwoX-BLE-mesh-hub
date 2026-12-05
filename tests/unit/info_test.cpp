// What the panels answered on 2026-12-05, see the research notes of the device repository
#include "check.h"
#include "mesh_info.h"
#include "mesh_report.h"

#include <cstring>

using namespace esphome::awox_mesh;

static Report decode(uint8_t command, std::initializer_list<uint8_t> data) {
  uint8_t packet[20] = {};
  packet[3] = 0x4B;
  packet[4] = 0x12;
  packet[7] = command;
  packet[8] = 0x60;
  packet[9] = 0x01;
  size_t i = 10;
  for (uint8_t byte : data)
    packet[i++] = byte;
  return decode_report(packet, sizeof(packet));
}

static void test_durations_of_the_color_loop() {
  const Report color = decode(0xD8, {0x01, 0x40, 0x1F, 0, 0});
  CHECK(color.kind == ReportKind::COLOR_DURATION && color.mesh_id == 4683 && color.duration == 8000);
  const Report fade = decode(0xD8, {0x02, 0xFF, 0x10, 0, 0});
  CHECK(fade.kind == ReportKind::FADE_DURATION && fade.duration == 4351);
}

static void test_the_clock_of_a_device() {
  const Report clock = decode(0xE9, {0xEA, 0x07, 0x0C, 0x05, 0x09, 0x20, 0x04});
  CHECK(clock.kind == ReportKind::CLOCK);
  CHECK(clock.year == 2026 && clock.month == 12 && clock.day == 5);
  CHECK(clock.hour == 9 && clock.minute == 32 && clock.second == 4);
}

static void test_the_schedules_are_kept_as_bytes() {
  const Report report = decode(0xD8, {0x07, 0x00, 0x80});
  CHECK(report.kind == ReportKind::SCHEDULES && report.raw[0] == 0x00 && report.raw[1] == 0x80);
}

static void test_the_firmware_in_the_long_advertisement() {
  const uint8_t long_form[] = {0x25, 0x10, 0x4B, 0x12, 0xB3, 0x38, 0x02, 0x02, 0x06, 0x4B, 0x12, 0x0B};
  CHECK(advertised_firmware(long_form, sizeof(long_form)) == "2.2.6");
  const uint8_t short_form[] = {0x25, 0x10, 0x4B, 0x12, 0xB3, 0x38};
  CHECK(advertised_firmware(short_form, sizeof(short_form)).empty());
  // Something else of the same company
  const uint8_t other[] = {0x02, 0x15, 0x43, 0x2F, 0x53, 0x49, 0x6E, 0x8D, 0x48, 0x06};
  CHECK(advertised_firmware(other, sizeof(other)).empty());
}

static void test_texts() {
  CHECK(format_clock(2026, 12, 5, 9, 32, 4) == "2026-12-05 09:32:04");
  const uint8_t groups[] = {10, 18};
  CHECK(format_groups(groups, 2) == "10, 18");
  CHECK(format_groups(groups, 0) == "none");
  const uint8_t bytes[] = {0x00, 0x80};
  CHECK(format_hex(bytes, 2) == "00 80");
  CHECK(format_product(0x25) == "0x25");
}

// Fault: once answered, durations and schedules were never asked again
static void test_what_is_asked_again_every_hour() {
  for (Info info : {Info::COLOR_DURATION, Info::FADE_DURATION, Info::CLOCK, Info::SCHEDULES})
    CHECK(asked_again(info));
  for (Info info : {Info::FIRMWARE, Info::HARDWARE, Info::MODEL, Info::MANUFACTURER, Info::PRODUCT, Info::MAC,
                    Info::GROUPS})
    CHECK(!asked_again(info));
}

void run_info_tests() {
  test_what_is_asked_again_every_hour();
  test_durations_of_the_color_loop();
  test_the_clock_of_a_device();
  test_the_schedules_are_kept_as_bytes();
  test_the_firmware_in_the_long_advertisement();
  test_texts();
}
