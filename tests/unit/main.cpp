#include "check.h"
#include "helpers.h"

int failures = 0;

void run_report_tests();
void run_intent_tests();
void run_sender_tests();
void run_light_tests();
void run_rules_tests();
void run_info_tests();
void run_disco_tests();
void run_ledfx_tests();

static void test_hex_of_high_bytes() {
  const std::string bytes{'\x01', '\xAB', '\xFF'};
  CHECK(esphome::awox_mesh::string_as_hex_string(bytes) == "01AB:FF:");
}

int main() {
  test_hex_of_high_bytes();
  run_report_tests();
  run_intent_tests();
  run_sender_tests();
  run_light_tests();
  run_rules_tests();
  run_info_tests();
  run_disco_tests();
  run_ledfx_tests();
  if (failures != 0) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("all unit tests passed\n");
  return 0;
}
