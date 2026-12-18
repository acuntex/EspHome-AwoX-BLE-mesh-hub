#pragma once

#ifdef USE_ESP32

#include <string>
#include <vector>
#include "helpers.h"
#include "mesh_destination.h"
#include "mesh_info.h"
#include <esp_bt_defs.h>
#include "esphome/components/esp32_ble/ble.h"

namespace esphome {
namespace awox_mesh {

using namespace esp32_ble;

class Group;

class Device : public MeshDestination {
  esp_bd_addr_t address_{
      0,
  };
  std::vector<Group *> groups_{};

 public:
  int mesh_id = 0;

  int product_id = 0;

  float power = 0.0f;
  float voltage = 0.0f;

  uint32_t last_online = 0;
  // When it was last reported to have gone offline, 0 never
  uint32_t offline_since = 0;

  uint32_t device_info_requested = 0;
  uint8_t info_requests = 0;
  // Set by the group report, which can get lost like any other
  bool groups_known = false;
  // Group reports this hour that were answered by adding groups of `keep_groups`
  uint8_t group_repairs = 0;
  // A group of `keep_groups` was missing while a show ran
  bool groups_after_show = false;

  // What the device told about itself, empty until then
  std::string info[INFO_COUNT];
  std::string schedule_slots[SCHEDULE_SLOTS];
  uint8_t schedule_slots_answered = 0;  // bit per slot, this hour
  // Times the diagnostics were asked for since the last hour started
  uint8_t diagnostics_requests = 0;
  uint32_t signal_published = 0;

  int dest() override { return this->mesh_id; };

  const char *type() const override { return "device"; }

  bool can_publish_state() override { return !!this->address_set(); };

  std::string address_str() const;

  std::string address_str_hex_only() const;

  uint64_t address_uint64() const;

  void set_address(unsigned char part3, unsigned char part4, unsigned char part5, unsigned char part6);

  bool address_set();

  std::string state_as_string() override;

  void add_group(Group *group);
  void clear_groups() { this->groups_.clear(); }

  std::vector<Group *> get_groups() const override;
};

}  // namespace awox_mesh
}  // namespace esphome

#endif
