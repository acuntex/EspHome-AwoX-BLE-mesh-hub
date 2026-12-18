#pragma once

#ifdef USE_ESP32

#include <map>
#include <vector>

#include "esphome/core/hal.h"
#include "esphome/components/esp32_ble_client/ble_client_base.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include "mesh_destination.h"
#include "mesh_entity.h"
#include "mesh_connection.h"
#include "group_state.h"
#include "mesh_rules.h"
#include "disco.h"
#include "ledfx.h"
#include "mesh_sender.h"
#include "device.h"
#include "group.h"

namespace esphome {
namespace awox_mesh {

using namespace esp32_ble_client;

struct FoundDevice {
  int rssi{0};
  uint32_t last_detected{0};
  esp32_ble_tracker::ESPBTDevice device;
  bool connected = false;
  // Connection attempts in a row that never got to pairing
  uint8_t failures = 0;
  uint32_t failed_at = 0;
  int mesh_id{0};
};

class AwoxMesh : public esp32_ble_tracker::ESPBTDeviceListener, public Component {
  uint32_t start;

  bool ready_to_connect = false;

  bool has_active_connection = false;

  // A device that just came online (got power again) can report before it has its power-on state.
  // The status is asked again a moment after the last device came online, one request for all of them.
  bool status_check_pending_ = false;
  uint32_t status_check_since_ = 0;

  uint32_t last_connection_attempt = 0;

  uint32_t last_found_device_cleanup = 0;

  int minimum_rssi = -90;

  std::string mesh_name = "";

  std::string mesh_password = "";

  std::string address_prefix = "A4:C1";

  bool start_up_delay_done();

  FoundDevice *add_to_found_devices(const esp32_ble_tracker::ESPBTDevice &device);

  FoundDevice *next_to_connect();
  bool is_address_in_use(uint64_t address) const;

  void sort_devices();

  void set_rssi_for_devices_that_are_not_available();

  // One tick of the sender and one packet for each link that may send
  void send_next();

  std::vector<LinkView> link_views_();
  void scene_(int dest, int scene, bool store);
  // Whether the change was handed to the mesh
  bool set_group_(int mesh_id, int group, bool member);
  // A show is a disco or a LedFx stream: colors sent past the sender, the panels restored afterwards
  bool show_running_() const { return this->disco_.running() || this->ledfx_show_; }
  void start_show_(const std::vector<int> &members, const std::vector<int> &destinations);
  // Ends the show. The members are restored once there is a link.
  void end_show_();
  // A command or scene reaching the show ends it, and disarms the receiver
  void stop_show_for_command_();
  void disarm_ledfx_for_command_(int dest);
  // Publishes what was held back for the members of a show
  void publish_held_back_();
  void run_ledfx_();
  void send_show_color_(int dest, uint8_t red, uint8_t green, uint8_t blue);
  // Restores what waits for it, `command` (nullptr for none) on top for the devices `dest` reaches
  void restore_after_disco_(int dest, const Command *command);
  void run_disco_();
  // Whether a command to `dest` reaches a device of the disco, or of the one just ended
  bool hits_disco_(int dest) const;
  std::vector<int> members_of_(int dest) const;
  void command_(int dest, const Command &command);
  void restore_(int mesh_id, const ReportValues &before, const Command &command, uint8_t tries = 0);
  void check_pending_restore_(Device *device, const ReportValues &values, bool someone_else);
  void forget_pending_restores_(int dest);
  // Gives up the open commands of what a command or scene for a group replaces
  void drop_group_members_(int dest);

  // Asks for what diagnostic sensors show and was not told yet
  void collect_diagnostics();

  void on_advertisement(const esp32_ble_tracker::ESPBTDevice &device);

  // Brings the shown values of a device up to date and publishes a change
  void refresh(Device *device);

  void apply_shown(Device *device);

  void command_group(int dest, const Command &command);

  void disconnect_connections_with_overlapping_mesh_ids();

  void disconnect_connection_with_overlapping_mesh_ids(int a, int b);

  bool mesh_id_allowed(int mesh_id);

  bool mac_addresses_allowed(const uint64_t address);

  void sync_and_publish_group_state(Group *group);

  void bind_entity(MeshDestination *destination);

  void log_unconfigured_device(Device *device);

  void log_unconfigured_group(Group *group);

  int count_unconfigured();

  bool can_publish_unconfigured();

  void publish_unconfigured(const char *entry);

  void publish_next_unconfigured();

 public:
  void set_version(const char *version) { this->version_ = version; }
  void set_mesh_name(const std::string &mesh_name) {
    ESP_LOGD("awox.mesh", "name: %s", mesh_name.c_str());
    this->mesh_name = mesh_name;
  }
  void set_mesh_password(const std::string &mesh_password) {
    ESP_LOGD("awox.mesh", "password set");
    this->mesh_password = mesh_password;
  }

  void add_allowed_mesh_id(const int mesh_id) { this->allowed_mesh_ids_.push_back(mesh_id); }

  void add_allowed_mac_address(const uint64_t mac_address) { this->allowed_mac_addresses_.push_back(mac_address); }

  void register_entity(MeshEntity *entity) { this->entities_.push_back(entity); }

#ifdef USE_TEXT_SENSOR
  void set_last_unconfigured_sensor(text_sensor::TextSensor *sensor) { this->last_unconfigured_sensor_ = sensor; }
#endif

#ifdef USE_SENSOR
  void set_active_connections_sensor(sensor::Sensor *sensor) { this->active_connections_sensor_ = sensor; }
  void set_online_devices_sensor(sensor::Sensor *sensor) { this->online_devices_sensor_ = sensor; }
  void set_unconfigured_devices_sensor(sensor::Sensor *sensor) { this->unconfigured_devices_sensor_ = sensor; }
#endif

  float get_setup_priority() const override;

  void setup() override;

  void dump_config() override;

  AwoxMesh() { this->start = esphome::millis(); }

  bool parse_device(const esp32_ble_tracker::ESPBTDevice &device) override;

  void on_scan_end() override { ESP_LOGD("awox.mesh", "scan end"); }

  void register_connection(MeshConnection *connection);

  void set_address_prefix(const std::string &address_prefix) {
    ESP_LOGI("awox.mesh", "address_prefix: %s", address_prefix.c_str());
    this->address_prefix = address_prefix;
  }

  void set_pairing_timeout(uint32_t timeout) { this->pairing_timeout_ = timeout; }
#ifdef USE_TIME
  void set_clock(time::RealTimeClock *clock) { this->clock_ = clock; }
#endif
  // The data of the time packet, false while there is no clock or it is not set yet
  bool time_packet_data(std::string &data);
  // For lambdas: put a device into a mesh group or take it out, its other groups stay
  void add_to_group(int mesh_id, int group) { this->set_group_(mesh_id, group, true); }
  void remove_from_group(int mesh_id, int group) { this->set_group_(mesh_id, group, false); }

  // For lambdas: a rainbow on a mesh group until stopped, a command to a member stops it too. What the members showed
  // is restored.
  void disco_start(int group);
  void disco_stop() {
    if (this->disco_.running())
      this->end_show_();
    this->restore_after_disco_(0, nullptr);
  }
  bool disco_running() const { return this->disco_.running(); }
  void set_disco_rate(int per_second) { this->disco_.set_rate(per_second); }
  void set_disco_auto_off(int minutes) { this->disco_.set_auto_off(minutes); }

  // For lambdas: take colors from LedFx (DDP). Armed, it takes over the panels while frames arrive and restores them
  // after 10 s of silence. A command to one of them, or a disco, disarms it.
  void ledfx_start();
  void ledfx_stop();
  bool ledfx_running() const { return this->ledfx_armed_; }
  // "g201, g202, 20051": one pixel per entry, group or device
  void set_ledfx_layout(const std::string &layout);
  void set_ledfx_rate(int per_second) { this->ledfx_.set_rate(per_second); }
  // The data of a UDP packet to the DDP port
  void ledfx_packet(const uint8_t *data, size_t size);

  // For lambdas: save what a device or group shows as scene `scene` in the lamps, or bring it back
  void store_scene(int dest, int scene) { this->scene_(dest, scene, true); }
  void recall_scene(int dest, int scene) { this->scene_(dest, scene, false); }
  // Sets a duration of a device's color loop and asks for it again
  // False when it could not be sent
  bool set_duration(int dest, bool fade, uint32_t milliseconds);
  // A duration as the device told it
  void on_duration(Device *device, bool fade, uint32_t milliseconds);
  void on_schedule(Device *device, const uint8_t *data, size_t size);
  // Before a group report is applied: it names all groups the device is in
  void forget_groups(Device *device);
  // Brings the state of all groups up to date
  void sync_groups();
  // After a group report: adds the groups of `keep_groups` the device is no longer in
  void restore_kept_groups(Device *device, const uint8_t *reported, size_t count);
  // From the configuration: a group of ours the device is to stay in
  void keep_in_group(int mesh_id, uint8_t group) { this->kept_groups_.push_back({mesh_id, group}); }
  // Something a device told about itself, shown when its entry has the sensor
  void set_info(Device *device, Info info, const std::string &value);
  void set_command_window(uint32_t window) { this->sender_.set_window(window); }
  void set_retry_delay(uint32_t delay) { this->sender_.set_retry_delay(delay); }

  void set_min_rssi(int min_rssi) { this->minimum_rssi = min_rssi; }

  void loop() override;

  Device *get_device(int dest);

  Device *get_device(const uint64_t address);

  Group *get_group(int dest, Device *device);

  // `changed` false when only what was held back is published
  void on_availability_changed(Device *device, bool changed = true);

  // True when another paired connection also reaches the mesh id
  bool linked_by_other_connection(int mesh_id, const MeshConnection *exclude);
  void request_status_from_other_connections(const MeshConnection *exclude);

  void on_device_identified(Device *device);

  void publish_state(MeshDestination *mesh_destination);
  void publish_power_measurement(Device *device);
  void publish_connected();

  // What an entity asks of its device or group
  void command(int dest, const Command &command);
  void on_online_report(Device *device, const ReportValues &values);
  bool has_other_paired_link(const MeshConnection *exclude);
  // False while the components are still being set up, nothing is a command then
  bool started() const { return this->started_; }


 protected:
  const char *version_{"unknown"};
  std::vector<MeshConnection *> connections_{};
  MeshSender sender_{};
  Disco disco_{};
  int disco_group_{0};
  LedReceiver ledfx_{};
  bool ledfx_armed_{false};
  bool ledfx_show_{false};
  // What the running or just ended show sends to
  std::vector<int> show_destinations_{};
  // All devices of the disco group, and what those that were reachable showed before
  std::vector<int> disco_members_{};
  std::vector<std::pair<int, ReportValues>> disco_before_{};
  // Restores given that their device has not confirmed: one that was out of reach gets it again when it is back
  std::vector<PendingRestore> restores_pending_{};
  // `keep_groups` of the devices
  struct KeptGroup {
    int mesh_id;
    uint8_t group;
  };
  std::vector<KeptGroup> kept_groups_{};
  // Late reports of disco colors say nothing about commands for a moment
  uint32_t disco_ended_{0};
  bool disco_settling_{false};
  uint32_t diagnostics_hour_{0};
#ifdef USE_TIME
  time::RealTimeClock *clock_{nullptr};
#endif
  bool started_{false};
  uint32_t pairing_timeout_{5000};
  std::vector<FoundDevice *> found_devices_{};
  std::vector<Device *> mesh_devices_{};
  std::vector<Group *> mesh_groups_{};
  std::vector<MeshEntity *> entities_{};
  std::vector<int> allowed_mesh_ids_{};
  std::vector<uint64_t> allowed_mac_addresses_{};

#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *last_unconfigured_sensor_{nullptr};
  // Position in the list of unconfigured devices and groups, see publish_next_unconfigured()
  int unconfigured_round_index_{0};
#endif

#ifdef USE_SENSOR
  sensor::Sensor *active_connections_sensor_{nullptr};
  sensor::Sensor *online_devices_sensor_{nullptr};
  sensor::Sensor *unconfigured_devices_sensor_{nullptr};
#endif

  void request_device_info(Device *device);
  void request_power_measurement(Device *device);
};

}  // namespace awox_mesh
}  // namespace esphome

#endif
