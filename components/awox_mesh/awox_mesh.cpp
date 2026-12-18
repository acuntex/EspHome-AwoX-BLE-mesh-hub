#ifdef USE_ESP32
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <math.h>
#include "awox_mesh.h"

#include "esphome/core/log.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome {
namespace awox_mesh {

static const char *const TAG = "awox.mesh";
static const int RSSI_NOT_AVAILABLE = -9999;
// Also the longest state Home Assistant accepts
static constexpr size_t ENTRY_BUFFER_SIZE = 256;
// Longest time a group keeps a commanded state while waiting for its members to report it
static constexpr uint32_t GROUP_COMMAND_HOLD_MS = 5000;

static bool id_in_vector(int mesh_id, const std::vector<int> &vector) {
  std::vector<int>::const_iterator position = std::find(vector.begin(), vector.end(), mesh_id);

  return position != vector.end();
}

float AwoxMesh::get_setup_priority() const { return setup_priority::AFTER_CONNECTION; }

void AwoxMesh::register_connection(MeshConnection *connection) {
  ESP_LOGD(TAG, "register_connection");

  this->connections_.push_back(connection);

  connection->mesh_name = this->mesh_name;
  connection->mesh_password = this->mesh_password;
  connection->mesh_ = this;
  connection->set_pairing_timeout(this->pairing_timeout_);

  connection->set_disconnect_callback([this]() {
    ESP_LOGI(TAG, "disconnected");

    this->publish_connected();
  });
}

FoundDevice *AwoxMesh::add_to_found_devices(const esp32_ble_tracker::ESPBTDevice &device) {
  FoundDevice *found_device;

  auto found = std::find_if(this->found_devices_.begin(), this->found_devices_.end(), [device](const FoundDevice *_f) {
    return _f->device.address_uint64() == device.address_uint64();
  });

  char addr_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  if (found != found_devices_.end()) {
    found_device = found_devices_.at(found - found_devices_.begin());
    ESP_LOGV(TAG, "Found existing device: %s", found_device->device.address_str_to(addr_buf));
  } else {
    ESP_LOGV(TAG, "Register device: %s", device.address_str_to(addr_buf));
    found_device = new FoundDevice();
    found_device->device = device;
    this->found_devices_.push_back(found_device);
  }

  found_device->rssi = device.get_rssi();
  found_device->last_detected = esphome::millis();

  this->set_rssi_for_devices_that_are_not_available();

  this->sort_devices();

  return found_device;
}

bool AwoxMesh::parse_device(const esp32_ble_tracker::ESPBTDevice &device) {
  char addr_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  const char *addr_str = device.address_str_to(addr_buf);

  if (strncmp(addr_str, this->address_prefix.c_str(), this->address_prefix.size()) != 0) {
    ESP_LOGV(TAG, "Skipped device %s - %s. RSSI: %d, address_prefix mismatch", device.get_name().c_str(), addr_str,
             (int) device.get_rssi());
    return false;
  }

  if (!this->mac_addresses_allowed(device.address_uint64())) {
    ESP_LOGV(TAG, "Skipped device %s - %s. RSSI: %d, not in mac_addresses_allowed", device.get_name().c_str(), addr_str,
             (int) device.get_rssi());
    return false;
  }

  const auto company = esp32_ble_tracker::ESPBTUUID::from_uint16(0x0160);
  for (const auto &manufacturer_data : device.get_manufacturer_datas()) {
    if (manufacturer_data.uuid == company &&
        !may_be_entry(manufacturer_data.data.data(), manufacturer_data.data.size())) {
      ESP_LOGV(TAG, "Skipped device %s: a remote or sensor is not connected to", addr_str);
      return false;
    }
  }

  add_to_found_devices(device);
  this->on_advertisement(device);

  ESP_LOGV(TAG, "Found Awox device %s - %s. RSSI: %d dB (total devices: %d)", device.get_name().c_str(), addr_str,
           (int) device.get_rssi(), this->found_devices_.size());

  return true;
}

void AwoxMesh::setup() {
  Component::setup();

  // A device without power since boot never reports, so it starts as offline
  for (MeshEntity *entity : this->entities_)
    entity->publish_online(false);

  this->set_interval("publish_connection", 5000, [this]() {
    this->publish_connected();
    this->publish_next_unconfigured();
  });

  this->set_interval("diagnostics", 10000, [this]() { this->collect_diagnostics(); });

  this->set_interval("plug_power_measurement", 5000, [this]() {
    for (Device *device : this->mesh_devices_) {
      if (device->online && device->entity != nullptr && device->entity->has_power_measurement())
        this->request_power_measurement(device);
    }
  });
}

void AwoxMesh::dump_config() {
  ESP_LOGCONFIG(TAG, "AwoX mesh:\n  Version: %s\n  Mesh name: %s\n  Configured devices and groups: %u", this->version_,
                this->mesh_name.c_str(), (unsigned) this->entities_.size());
  for (Device *device : this->mesh_devices_) {
    if (device->identified && device->entity == nullptr)
      this->log_unconfigured_device(device);
  }
  for (Group *group : this->mesh_groups_) {
    if (group->identified && group->entity == nullptr && !group->get_devices().empty())
      this->log_unconfigured_group(group);
  }
}

bool AwoxMesh::start_up_delay_done() {
  return esphome::millis() - this->start > 10000 && this->found_devices_.size() > 0;
}

void AwoxMesh::loop() {
  // Every component is set up by now
  this->started_ = true;

  this->run_disco_();
  this->run_ledfx_();
  this->send_next();

  if (!ready_to_connect && this->start_up_delay_done()) {
    ready_to_connect = true;
  }

  if (!ready_to_connect) {
    return;
  }

  const uint32_t now = esphome::millis();

  if (status_check_due(this->status_check_pending_, now - this->status_check_since_,
                       this->show_running_() || this->disco_settling_)) {
    this->status_check_pending_ = false;
    ESP_LOGD(TAG, "Request status again, a device came online");
    this->request_status_from_other_connections(nullptr);
  }

  const uint32_t since_last_attempt = now - this->last_connection_attempt;

  if ((!this->has_active_connection && since_last_attempt > 5000) || since_last_attempt > 20000) {
    this->last_connection_attempt = now;

    this->disconnect_connections_with_overlapping_mesh_ids();

    // A failed open can leave a slot idle with its address; release it, or it is never used again
    for (auto *connection : this->connections_) {
      if (connection->get_address() != 0 && connection->state() == esp32_ble_tracker::ClientState::IDLE)
        connection->set_address(0);
    }

    for (auto *connection : this->connections_) {
      // Only reuse a slot once it is idle: a CLOSE event of the previous link may still be on its way
      if (connection->get_address() == 0 && connection->state() == esp32_ble_tracker::ClientState::IDLE) {
        auto *found_device = this->next_to_connect();

        if (found_device == nullptr) {
          ESP_LOGD(TAG, "No devices found to connect to");
          break;
        }

        char addr_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
        if (found_device->connected) {
          ESP_LOGI(TAG, "Skipped to connect %s => rssi: %d already connected!!",
                   found_device->device.address_str_to(addr_buf), (int) found_device->rssi);
          break;
        }

        ESP_LOGI(TAG, "Try to connect %s => rssi: %d", found_device->device.address_str_to(addr_buf),
                 (int) found_device->rssi);

        connection->connect_to(found_device);

        // max 1 new connection per loop()
        break;
      }
    }
  }

  for (auto *device : this->mesh_devices_) {
    if (device_info_due(device->identified, device->groups_known, device->info_requests, device->device_info_requested,
                        esphome::millis())) {
      ESP_LOGD(TAG, "Request info again for %u", device->mesh_id);
      this->request_device_info(device);
    }
  }

  for (Group *group : this->mesh_groups_) {
    if (!group->identified && group->product_id != 0) {
      group->identified = true;
      if (group->entity == nullptr)
        this->log_unconfigured_group(group);
    }
  }

  // Adverts trigger the cleanup themselves, this covers the case that none arrive anymore
  if (now - this->last_found_device_cleanup >= 20000) {
    this->set_rssi_for_devices_that_are_not_available();
  }
}

void AwoxMesh::disconnect_connections_with_overlapping_mesh_ids() {
  const int connections_count = this->connections_.size();
  for (int i = 0; i < connections_count; i++) {
    for (int j = i + 1; j < connections_count; j++) {
      if (this->connections_[i]->connected() && this->connections_[j]->connected()) {
        this->disconnect_connection_with_overlapping_mesh_ids(i, j);
      }
    }
  }
}

void AwoxMesh::disconnect_connection_with_overlapping_mesh_ids(const int a, const int b) {
  const int which = overlapping_link_to_drop(this->connections_[a]->get_linked_mesh_ids(),
                                             this->connections_[b]->get_linked_mesh_ids());
  if (which < 0)
    return;
  const int drop = which == 0 ? a : b;
  ESP_LOGI(TAG, "Disconnect connection %u [%s] due to overlapping mesh_id's with other connection", drop,
           this->connections_[drop]->address_str());
  this->connections_[drop]->release_linked_mesh_ids(true);
  this->connections_[drop]->disconnect();
}

void AwoxMesh::sort_devices() {
  std::stable_sort(this->found_devices_.begin(), this->found_devices_.end(),
                   [](FoundDevice *a, FoundDevice *b) { return a->rssi > b->rssi; });
}

bool AwoxMesh::is_address_in_use(uint64_t address) const {
  for (auto *connection : this->connections_) {
    if (connection->get_address() == address)
      return true;
  }
  return false;
}

FoundDevice *AwoxMesh::next_to_connect() {
  char addr_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  for (auto *found_device : this->found_devices_) {
    if (found_device->mesh_id == 0) {
      Device *device = this->get_device(found_device->device.address_uint64());
      if (device != nullptr) {
        ESP_LOGD(TAG, "Set mesh_id %u for device %s", device->mesh_id, found_device->device.address_str_to(addr_buf));
        found_device->mesh_id = device->mesh_id;
      }
    }
  }

  ESP_LOGD(TAG, "Total devices: %d", this->found_devices_.size());
  for (auto *found_device : this->found_devices_) {
    ESP_LOGD(TAG, "Available device %s [%u] => rssi: %d", found_device->device.address_str_to(addr_buf),
             found_device->mesh_id, (int) found_device->rssi);
  }

  std::vector<int> linked_mesh_ids;
  for (auto *connection : this->connections_) {
    if (connection->connected()) {
      copy(connection->get_linked_mesh_ids().begin(), connection->get_linked_mesh_ids().end(),
           std::back_inserter(linked_mesh_ids));
    }
  }
  sort(linked_mesh_ids.begin(), linked_mesh_ids.end());
  linked_mesh_ids.erase(unique(linked_mesh_ids.begin(), linked_mesh_ids.end()), linked_mesh_ids.end());

  int known_mesh_devices = 0;
  int identified_mesh_devices = 0;
  for (auto *mesh_device : this->mesh_devices_) {
    known_mesh_devices++;
    if (mesh_device->product_id) {
      identified_mesh_devices++;
    }
  }

  ESP_LOGD(
      TAG,
      "Currently %d mesh devices reachable through active connections (%d currently known and %d fully recognized)",
      linked_mesh_ids.size(), known_mesh_devices, identified_mesh_devices);

  for (auto *found_device : this->found_devices_) {
    // Longer after every failed attempt: up to 2 minutes, but only 30 s while nothing else is connected
    if (!may_connect_again(found_device->failures, esphome::millis() - found_device->failed_at,
                           this->has_active_connection))
      continue;
    if (!found_device->connected && found_device->rssi >= this->minimum_rssi) {
      // A second connection to the same device would re-pair it and break the first connection's session key
      if (this->is_address_in_use(found_device->device.address_uint64())) {
        ESP_LOGD(TAG, "Device %s is already used by a connection, skipped",
                 found_device->device.address_str_to(addr_buf));
        continue;
      }
      // unknown mesh_id then the device is definitly not in reach of our current connection
      if (found_device->mesh_id == 0) {
        ESP_LOGD(TAG, "Try to connecty to device %s no mesh id known yet",
                 found_device->device.address_str_to(addr_buf));
        return found_device;
      }
      // No active connection for found device
      if (!id_in_vector(found_device->mesh_id, linked_mesh_ids)) {
        ESP_LOGD(TAG, "Try to connecty to device %s [%u] no active connection found for this device",
                 found_device->device.address_str_to(addr_buf), found_device->mesh_id);
        return found_device;
      }
    }
  }

  return nullptr;
}

void AwoxMesh::set_rssi_for_devices_that_are_not_available() {
  this->last_found_device_cleanup = esphome::millis();
  char addr_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  for (auto *found_device : this->found_devices_) {
    if (found_device->rssi > RSSI_NOT_AVAILABLE &&
        this->last_found_device_cleanup - found_device->last_detected > 20000) {
      ESP_LOGD(TAG, "Clear RSSI for %s [%u] not found the last 20 seconds",
               found_device->device.address_str_to(addr_buf), found_device->mesh_id);
      found_device->rssi = RSSI_NOT_AVAILABLE;
    }
  }
}

bool AwoxMesh::mac_addresses_allowed(const uint64_t address) {
  if (this->allowed_mac_addresses_.size() == 0) {
    return true;
  }

  std::vector<uint64_t>::iterator position =
      std::find(this->allowed_mac_addresses_.begin(), this->allowed_mac_addresses_.end(), address);

  return position != this->allowed_mac_addresses_.end();
}

bool AwoxMesh::mesh_id_allowed(int mesh_id) {
  if (this->allowed_mesh_ids_.size() == 0) {
    return true;
  }

  std::vector<int>::iterator position =
      std::find(this->allowed_mesh_ids_.begin(), this->allowed_mesh_ids_.end(), mesh_id);

  return position != this->allowed_mesh_ids_.end();
}

Device *AwoxMesh::get_device(const uint64_t address) {
  auto found = std::find_if(this->mesh_devices_.begin(), this->mesh_devices_.end(),
                            [address](const Device *_f) { return _f->address_uint64() == address; });

  if (found != mesh_devices_.end()) {
    return mesh_devices_.at(found - mesh_devices_.begin());
  }

  return nullptr;
}

Device *AwoxMesh::get_device(int mesh_id) {
  auto found = std::find_if(this->mesh_devices_.begin(), this->mesh_devices_.end(),
                            [mesh_id](const Device *_f) { return _f->mesh_id == mesh_id; });

  if (found != mesh_devices_.end()) {
    Device *ptr = mesh_devices_.at(found - mesh_devices_.begin());
    ESP_LOGV(TAG, "Found existing mesh_id: %u, Number of found mesh devices = %d", ptr->mesh_id,
             this->mesh_devices_.size());
    return ptr;
  }

  if (!this->mesh_id_allowed(mesh_id)) {
    ESP_LOGV(TAG, "Mesh_id: %u ignored, not part of allowed_mesh_ids", mesh_id);
    return nullptr;
  }

  Device *device = new Device;
  device->mesh_id = mesh_id;
  this->bind_entity(device);
  this->mesh_devices_.push_back(device);

  ESP_LOGI(TAG, "Added mesh_id: %d, Number of found mesh devices = %d", device->mesh_id, this->mesh_devices_.size());

  this->request_device_info(device);

  return device;
}

Group *AwoxMesh::get_group(int dest, Device *device) {
  ESP_LOGVV(TAG, "get group_id: %d", dest);

  auto found = std::find_if(this->mesh_groups_.begin(), this->mesh_groups_.end(),
                            [dest](const Group *_f) { return _f->group_id == dest; });

  if (found != mesh_groups_.end()) {
    Group *group = mesh_groups_.at(found - mesh_groups_.begin());
    ESP_LOGD(TAG, "Found existing group_id: %d, Number of found mesh groups = %d", group->group_id,
             this->mesh_groups_.size());

    group->add_device(device);
    device->add_group(group);

    this->sync_and_publish_group_state(group);
    return group;
  }

  Group *group = new Group;
  group->group_id = dest;
  group->product_id = device->product_id;
  this->bind_entity(group);

  group->add_device(device);
  device->add_group(group);

  this->mesh_groups_.push_back(group);

  ESP_LOGI(TAG, "Added group_id: %d, Number of found mesh groups = %d", dest, this->mesh_groups_.size());

  this->sync_and_publish_group_state(group);

  return group;
}

void AwoxMesh::publish_connected() {
  this->has_active_connection = false;
  int active_connections = 0;
  int online_devices = 0;

  std::vector<int> linked_mesh_ids;
  for (auto *connection : this->connections_) {
    if (connection->connected()) {
      active_connections++;
      this->has_active_connection = true;
      copy(connection->get_linked_mesh_ids().begin(), connection->get_linked_mesh_ids().end(),
           std::back_inserter(linked_mesh_ids));
    }
  }
  sort(linked_mesh_ids.begin(), linked_mesh_ids.end());
  linked_mesh_ids.erase(unique(linked_mesh_ids.begin(), linked_mesh_ids.end()), linked_mesh_ids.end());
  online_devices = linked_mesh_ids.size();

#ifdef USE_SENSOR
  if (this->active_connections_sensor_ != nullptr &&
      (!this->active_connections_sensor_->has_state() ||
       this->active_connections_sensor_->get_raw_state() != active_connections)) {
    this->active_connections_sensor_->publish_state(active_connections);
  }
  if (this->online_devices_sensor_ != nullptr &&
      (!this->online_devices_sensor_->has_state() || this->online_devices_sensor_->get_raw_state() != online_devices)) {
    this->online_devices_sensor_->publish_state(online_devices);
  }
  const int unconfigured = this->count_unconfigured();
  if (this->unconfigured_devices_sensor_ != nullptr &&
      (!this->unconfigured_devices_sensor_->has_state() ||
       this->unconfigured_devices_sensor_->get_raw_state() != unconfigured)) {
    this->unconfigured_devices_sensor_->publish_state(unconfigured);
  }
#endif
}

bool AwoxMesh::linked_by_other_connection(int mesh_id, const MeshConnection *exclude) {
  for (auto *connection : this->connections_) {
    if (connection != exclude && connection->connected() && connection->mesh_paired_ &&
        connection->mesh_id_linked(mesh_id))
      return true;
  }
  return false;
}

void AwoxMesh::request_status_from_other_connections(const MeshConnection *exclude) {
  for (auto *connection : this->connections_) {
    if (connection != exclude && connection->mesh_paired_)
      connection->status_wanted_ = true;
  }
}

void AwoxMesh::on_availability_changed(Device *device, bool changed) {
  // Back, for example switched on at the wall: what is still to learn of it is asked quickly again
  if (changed && device->online && (!device->identified || !device->groups_known))
    device->info_requests = 0;
  ESP_LOGI(TAG, "Device %d is %s", device->mesh_id, device->online ? "online" : "offline");
  if (changed && device->online && device->entity != nullptr) {
    this->status_check_pending_ = true;
    this->status_check_since_ = esphome::millis();
  }
  if (device->entity != nullptr)
    device->entity->publish_online(device->online);
}

void AwoxMesh::bind_entity(MeshDestination *destination) {
  const int dest = destination->dest();
  for (MeshEntity *entity : this->entities_) {
    if (entity->get_dest() == dest) {
      destination->entity = entity;
      entity->set_destination(destination);
      return;
    }
  }
}

int AwoxMesh::count_unconfigured() {
  int count = 0;
  for (Device *device : this->mesh_devices_) {
    if (device->identified && device->entity == nullptr)
      count++;
  }
  // A group all devices have left is none any more
  for (Group *group : this->mesh_groups_) {
    if (group->identified && group->entity == nullptr && !group->get_devices().empty())
      count++;
  }
  return count;
}

// One line of YAML flow style, so it can be copied from the Home Assistant state as is.
// The type is left empty on purpose: look up the product id in the README or use the helper page.
static void format_device_entry(char *buffer, size_t size, Device *device) {
  snprintf(buffer, size, "- {mesh_id: %d, name: \"Device %d\", type: }  # product 0x%02X, mac %s", device->mesh_id,
           device->mesh_id, device->product_id, device->address_str().c_str());
}

static void format_group_entry(char *buffer, size_t size, Group *group) {
  snprintf(buffer, size, "- {group_id: %d, name: \"Group %d\", type: }  # product 0x%02X", group->group_id,
           group->group_id, group->product_id);
}

void AwoxMesh::log_unconfigured_device(Device *device) {
  char entry[ENTRY_BUFFER_SIZE];
  format_device_entry(entry, sizeof(entry), device);
  ESP_LOGI(TAG, "Mesh device %d is not configured. Add it to awox_mesh -> devices:\n  %s", device->mesh_id, entry);
  this->publish_unconfigured(entry);
}

void AwoxMesh::log_unconfigured_group(Group *group) {
  char entry[ENTRY_BUFFER_SIZE];
  format_group_entry(entry, sizeof(entry), group);
  ESP_LOGI(TAG, "Mesh group %d is not configured. Add it to awox_mesh -> groups:\n  %s", group->group_id, entry);
  this->publish_unconfigured(entry);
}

bool AwoxMesh::can_publish_unconfigured() {
#ifdef USE_TEXT_SENSOR
  if (this->last_unconfigured_sensor_ == nullptr)
    return false;
#ifdef USE_API
  // Home Assistant only keeps states it received, so wait until it listens
  if (api::global_api_server == nullptr || !api::global_api_server->is_connected_with_state_subscription())
    return false;
#endif
  return true;
#else
  return false;
#endif
}

void AwoxMesh::publish_unconfigured(const char *entry) {
#ifdef USE_TEXT_SENSOR
  if (this->can_publish_unconfigured())
    this->last_unconfigured_sensor_->publish_state(entry);
#endif
}

void AwoxMesh::publish_next_unconfigured() {
#ifdef USE_TEXT_SENSOR
  if (!this->can_publish_unconfigured()) {
    // Go through the whole list again once Home Assistant (re)connects
    this->unconfigured_round_index_ = 0;
    return;
  }

  // Publish the next one each status update, so each entry gets its own place in the history
  int index = 0;
  char entry[ENTRY_BUFFER_SIZE];
  for (Device *device : this->mesh_devices_) {
    if (device->identified && device->entity == nullptr && index++ == this->unconfigured_round_index_) {
      format_device_entry(entry, sizeof(entry), device);
      this->last_unconfigured_sensor_->publish_state(entry);
      this->unconfigured_round_index_++;
      return;
    }
  }
  for (Group *group : this->mesh_groups_) {
    if (group->identified && group->entity == nullptr && !group->get_devices().empty() &&
        index++ == this->unconfigured_round_index_) {
      format_group_entry(entry, sizeof(entry), group);
      this->last_unconfigured_sensor_->publish_state(entry);
      this->unconfigured_round_index_++;
      return;
    }
  }
#endif
}

void AwoxMesh::sync_and_publish_group_state(Group *group) {
  ESP_LOGV(TAG, "Sync %s", group->state_as_string().c_str());

  std::vector<MemberState> members;
  for (Device *device : group->get_devices()) {
    if (group->product_id == 0 && device->identified)
      group->product_id = device->product_id;
    members.push_back({device->online, device->reported, device->shown_values()});
  }
  const GroupState combined = combine_members(members);
  const bool online = combined.online;
  const bool state = combined.state;
  const bool all_devices_same_state = combined.same_look;
  const bool color_mode = combined.values.color_mode;
  const bool sequence_mode = combined.values.sequence_mode;
  const bool candle_mode = combined.values.candle_mode;
  const unsigned char white_brightness = combined.values.white_brightness;
  const unsigned char temperature = combined.values.temperature;
  const unsigned char color_brightness = combined.values.color_brightness;
  const unsigned char R = combined.values.red;
  const unsigned char G = combined.values.green;
  const unsigned char B = combined.values.blue;

  group->online = online;

  if (group->command_pending) {
    bool members_agree = state == group->state;
    if (members_agree && state && all_devices_same_state) {
      members_agree = color_mode == group->color_mode && sequence_mode == group->sequence_mode &&
                      candle_mode == group->candle_mode;
      if (members_agree && color_mode) {
        members_agree = color_brightness == group->color_brightness && R == group->R && G == group->G && B == group->B;
      } else if (members_agree) {
        members_agree = white_brightness == group->white_brightness && temperature == group->temperature;
      }
    }

    if (members_agree || millis() - group->command_time >= GROUP_COMMAND_HOLD_MS) {
      group->command_pending = false;
    } else {
      ESP_LOGV(TAG, "Group %d: members have not all applied the last command yet", group->group_id);
      this->publish_state(group);
      return;
    }
  }

  group->state = state;

  if (all_devices_same_state) {
    // With a member that reported, the look of the group is known
    group->reported = group->reported || combined.reported;
    group->color_mode = color_mode;
    group->sequence_mode = sequence_mode;
    group->candle_mode = candle_mode;
    group->white_brightness = white_brightness;
    group->temperature = temperature;
    group->color_brightness = color_brightness;
    group->R = R;
    group->G = G;
    group->B = B;
    ESP_LOGD(TAG, "Sync group state, %s", group->state_as_string().c_str());
  } else {
    ESP_LOGV(TAG, "No sync of group state, %s", group->state_as_string().c_str());
  }

  this->publish_state(group);
}

void AwoxMesh::publish_state(MeshDestination *mesh_destination) {
  // The colors of a disco are not worth a state change each
  const bool disco = this->show_running_() || this->disco_settling_;
  if (disco && id_in_vector(mesh_destination->dest(), this->disco_members_))
    return;
  ESP_LOGV(TAG, "Publish: %s", mesh_destination->state_as_string().c_str());

  if (mesh_destination->entity != nullptr)
    mesh_destination->entity->publish_mesh_state();

  for (Group *group : mesh_destination->get_groups()) {
    this->sync_and_publish_group_state(group);
  }
}

void AwoxMesh::on_device_identified(Device *device) {
  if (device->identified) {
    return;
  }

  if (!device->address_set()) {
    ESP_LOGW(TAG, "[%d] Mac address not known yet", device->mesh_id);
    return;
  }

  device->identified = true;
  this->set_info(device, Info::PRODUCT, format_product(device->product_id));
  this->set_info(device, Info::MODEL, model_of_product(device->product_id));
  this->set_info(device, Info::MAC, device->address_str());

  if (device->entity == nullptr)
    this->log_unconfigured_device(device);
}

bool AwoxMesh::has_other_paired_link(const MeshConnection *exclude) {
  for (auto *connection : this->connections_) {
    if (connection != exclude && connection->is_paired_link())
      return true;
  }
  return false;
}

std::vector<LinkView> AwoxMesh::link_views_() {
  std::vector<LinkView> links;
  for (auto *connection : this->connections_)
    links.push_back({connection->is_paired_link(), connection->get_linked_mesh_ids()});
  return links;
}

void AwoxMesh::send_next() {
  this->sender_.set_link_up(this->has_other_paired_link(nullptr));
  this->sender_.tick(esphome::millis());

  // Wishes that ended since the last time change what is shown
  // By index: publishing runs automations, which may add a device
  for (size_t i = 0; i < this->mesh_devices_.size(); i++) {
    if (this->mesh_devices_[i]->commanded)
      this->refresh(this->mesh_devices_[i]);
  }

  std::vector<LinkView> links;
  for (size_t i = 0; i < this->connections_.size(); i++) {
    auto *connection = this->connections_[i];
    if (!connection->ready_to_send())
      continue;
    Packet packet;
    // The view of the links is only built when there is something to send, and once for all links
    auto takes = [this, &links, i](int dest) {
      if (links.empty())
        links = this->link_views_();
      return link_takes(links, i, dest);
    };
    if (this->sender_.take(esphome::millis(), takes, packet))
      connection->send(packet);
  }
}

bool AwoxMesh::time_packet_data(std::string &data) {
#ifdef USE_TIME
  if (this->clock_ == nullptr)
    return false;
  const ESPTime now = this->clock_->now();
  if (!now.is_valid())
    return false;
  data = time_data(now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
  return true;
#else
  return false;
#endif
}

bool AwoxMesh::set_duration(int dest, bool fade, uint32_t milliseconds) {
  if (this->sender_.set_duration(dest, fade, milliseconds))
    return true;
  ESP_LOGW(TAG, "No connection to the mesh, the duration is not set");
  return false;
}

void AwoxMesh::on_duration(Device *device, bool fade, uint32_t milliseconds) {
  this->set_info(device, fade ? Info::FADE_DURATION : Info::COLOR_DURATION, std::to_string(milliseconds));
  if (device->entity != nullptr)
    device->entity->publish_duration(fade, milliseconds);
}

void AwoxMesh::on_schedule(Device *device, const uint8_t *data, size_t size) {
  ESP_LOGD(TAG, "Schedule reply of device %d: %s", device->mesh_id, format_hex(data, size).c_str());
  ScheduleSlot slot;
  std::string text;
  if (!decode_schedule(data, size, slot, text)) {
    return;
  }
  device->schedule_slots[static_cast<size_t>(slot)] = text;
  device->schedule_slots_answered |= 1 << static_cast<size_t>(slot);
  this->set_info(device, Info::SCHEDULES, format_schedules(device->schedule_slots));
}

void AwoxMesh::set_info(Device *device, Info info, const std::string &value) {
  if (value.empty())
    return;
  device->info[static_cast<size_t>(info)] = value;
  if (device->entity != nullptr)
    device->entity->publish_info(info, value);
}

void AwoxMesh::collect_diagnostics() {
  // The standard device information only comes from the node a link is connected to
  for (auto *connection : this->connections_) {
    if (!connection->is_paired_link())
      continue;
    Device *device = this->get_device(connection->get_address());
    if (device == nullptr)
      continue;
    for (size_t i = 0; i < INFO_COUNT; i++)
      this->set_info(device, static_cast<Info>(i), connection->node_info[i]);
  }

  // Once an hour everything is asked again: the clock moves on, and a lost answer gets another chance
  const bool new_hour = esphome::millis() - this->diagnostics_hour_ >= 3600000;
  if (new_hour)
    this->diagnostics_hour_ = esphome::millis();

  for (Device *device : this->mesh_devices_) {
    if (new_hour) {
      // Groups change in the app: asked again, what is known stays until the answer. One that is not there is not
      // asked, its turn comes in the hour it is back.
      if (device->online) {
        device->groups_known = false;
        device->info_requests = 0;
      }
      device->diagnostics_requests = 0;
      device->group_repairs = 0;
      for (size_t i = 0; i < INFO_COUNT; i++) {
        if (asked_again(static_cast<Info>(i)))
          device->info[i].clear();
      }
      // The texts stay shown until the answers replace them
      device->schedule_slots_answered = 0;
    }
    // An attempt only counts once the questions of the one before have left
    if (!device->online || device->entity == nullptr || device->diagnostics_requests >= 3 ||
        this->sender_.has_requests(device->mesh_id))
      continue;
    bool asked = false;
    auto ask = [&](bool wanted, Info info, Request request) {
      if (wanted && device->info[static_cast<size_t>(info)].empty()) {
        this->sender_.request(device->mesh_id, request);
        asked = true;
      }
    };
    const MeshEntity *entity = device->entity;
    ask(entity->wants_info(Info::COLOR_DURATION) || entity->has_duration_number(false), Info::COLOR_DURATION,
        Request::COLOR_DURATION_QUERY);
    ask(entity->wants_info(Info::FADE_DURATION) || entity->has_duration_number(true), Info::FADE_DURATION,
        Request::FADE_DURATION_QUERY);
    ask(entity->wants_info(Info::CLOCK), Info::CLOCK, Request::CLOCK_QUERY);
    if (entity->wants_info(Info::SCHEDULES)) {
      for (size_t slot = 0; slot < SCHEDULE_SLOTS; slot++) {
        if ((device->schedule_slots_answered & (1 << slot)) == 0) {
          this->sender_.request(device->mesh_id, Request::SCHEDULE_QUERY, slot);
          asked = true;
        }
      }
    }
    if (asked)
      device->diagnostics_requests++;
  }
}

// Firmware version (active scan only) and signal strength as the hub receives it
void AwoxMesh::on_advertisement(const esp32_ble_tracker::ESPBTDevice &advert) {
  Device *device = this->get_device(advert.address_uint64());
  if (device == nullptr || device->entity == nullptr)
    return;
  if (device->entity->wants_signal() &&
      (device->signal_published == 0 || esphome::millis() - device->signal_published >= 60000)) {
    device->signal_published = esphome::millis();
    device->entity->publish_signal(advert.get_rssi());
  }
  const auto company = esp32_ble_tracker::ESPBTUUID::from_uint16(0x0160);
  for (const auto &manufacturer_data : advert.get_manufacturer_datas()) {
    if (manufacturer_data.uuid != company)
      continue;
    this->set_info(device, Info::FIRMWARE,
                   advertised_firmware(manufacturer_data.data.data(), manufacturer_data.data.size()));
    this->set_info(device, Info::HARDWARE,
                   advertised_hardware(manufacturer_data.data.data(), manufacturer_data.data.size()));
  }
}

void AwoxMesh::apply_shown(Device *device) {
  device->set_shown(this->sender_.destination(device->mesh_id).overlay(device->reported_values));
}

void AwoxMesh::refresh(Device *device) {
  const MeshDestinationState before = device->state_as_char();
  this->apply_shown(device);
  const MeshDestinationState after = device->state_as_char();
  if (memcmp(before.state, after.state, sizeof(before.state)) != 0)
    this->publish_state(device);
}

void AwoxMesh::on_online_report(Device *device, const ReportValues &values) {
  // Not captured when the show started, for example switched on at the wall since: this is the last moment before
  // the colors of the show replace what is known of it
  if (joins_show(this->show_running_(), id_in_vector(device->mesh_id, this->disco_members_),
                 has_snapshot(this->disco_before_, device->mesh_id))) {
    this->disco_before_.emplace_back(device->mesh_id,
                                     joined_snapshot(device->reported, device->shown_values(), values));
    this->sender_.destination(device->mesh_id).drop();
  }
  device->reported = true;
  device->reported_values = values;
  const bool disco = this->show_running_() || this->disco_settling_;
  const bool someone_else = !(disco && id_in_vector(device->mesh_id, this->disco_members_)) &&
                            this->sender_.destination(device->mesh_id).report(values, esphome::millis());
  if (someone_else)
    ESP_LOGI(TAG, "Device %d was changed by someone else, giving up the open command", device->mesh_id);
  this->check_pending_restore_(device, values, someone_else);
  this->apply_shown(device);
}

void AwoxMesh::check_pending_restore_(Device *device, const ReportValues &values, bool someone_else) {
  const int mesh_id = device->mesh_id;
  auto pending = std::find_if(this->restores_pending_.begin(), this->restores_pending_.end(),
                              [mesh_id](const PendingRestore &restore) { return restore.mesh_id == mesh_id; });
  if (pending == this->restores_pending_.end())
    return;
  const bool open = this->sender_.destination(mesh_id).has_open_wishes();
  const Pending verdict = pending_restore(*pending, open, someone_else, values);
  if (verdict == Pending::KEEP) {
    // Only right after the show a color is surely a late one of it, later it can be someone's choice
    if (this->disco_settling_ && id_in_vector(mesh_id, this->disco_members_))
      seen_before_restoring(*pending, true, values);
    return;
  }
  // Without a link the packets would run out again: the next report decides
  if (verdict == Pending::AGAIN && !this->has_other_paired_link(nullptr))
    return;
  const PendingRestore given = *pending;
  this->restores_pending_.erase(pending);
  // During a show its members are captured, see start_show_(): this one is none of them
  if (verdict == Pending::AGAIN) {
    ESP_LOGI(TAG, "Device %d still has the color of the last show, restoring it again", mesh_id);
    this->restore_(mesh_id, given.before, restoring_command(given.before), given.tries + 1);
  }
}

void AwoxMesh::forget_pending_restores_(int dest) {
  // As for open commands, see drop_group_members_(): a group whose members are not known can be any device
  std::vector<int> hit{dest};
  if (dest >= GROUP_DESTINATION) {
    std::vector<int> all;
    for (Device *device : this->mesh_devices_)
      all.push_back(device->mesh_id);
    hit = replaced_by_group_command(dest - GROUP_DESTINATION, this->members_of_(dest), all);
  }
  this->restores_pending_.erase(
      std::remove_if(this->restores_pending_.begin(), this->restores_pending_.end(),
                     [&hit](const PendingRestore &restore) { return id_in_vector(restore.mesh_id, hit); }),
      this->restores_pending_.end());
}

void AwoxMesh::command(int dest, const Command &command) {
  this->disarm_ledfx_for_command_(dest);
  // The command is what counts from here on, not a restore that did not get through
  this->forget_pending_restores_(dest);
  // Without a link a restore waits: a command meanwhile changes what is to be restored
  if (!this->show_running_() && !this->disco_before_.empty() && !this->has_other_paired_link(nullptr)) {
    const std::vector<int> members = this->members_of_(dest);
    for (auto &member : this->disco_before_) {
      if (hits_any(dest, members, {member.first}))
        member.second = apply_command(member.second, command);
    }
  }
  if (!this->hits_disco_(dest)) {
    this->command_(dest, command);
    return;
  }
  this->stop_show_for_command_();
  // For a group first the group packet, then what each member gets besides it
  if (dest >= GROUP_DESTINATION) {
    this->command_(dest, command);
    this->restore_after_disco_(dest, &command);
    return;
  }
  const bool restored = std::any_of(this->disco_before_.begin(), this->disco_before_.end(),
                                    [dest](const std::pair<int, ReportValues> &member) { return member.first == dest; });
  this->restore_after_disco_(dest, &command);
  // Without a restore of its own, or one still waiting for a link, the command goes as it is
  if (!restored || !this->disco_before_.empty())
    this->command_(dest, command);
}

void AwoxMesh::command_(int dest, const Command &command) {
  if (dest >= GROUP_DESTINATION) {
    this->command_group(dest, command);
    return;
  }
  Device *device = this->get_device(dest);
  std::vector<int> groups;
  if (device != nullptr) {
    for (Group *group : device->get_groups())
      groups.push_back(group->group_id);
  }
  // This device's scenes are replaced, those of its groups and of everyone only partly
  this->sender_.command_given(dest);
  for (int touched : touched_by_command(dest, groups)) {
    if (touched != dest)
      this->sender_.command_overlaps(touched);
  }
  this->sender_.destination(dest).command(command, esphome::millis());
  if (device == nullptr)
    return;
  device->commanded = true;
  this->refresh(device);
}

void AwoxMesh::drop_group_members_(int dest) {
  const int group_id = dest - GROUP_DESTINATION;
  Group *group = nullptr;
  for (Group *candidate : this->mesh_groups_) {
    if (candidate->group_id == group_id)
      group = candidate;
  }
  // The group command replaces whatever its members were still waiting for
  std::vector<int> members, all;
  if (group != nullptr) {
    for (Device *device : group->get_devices())
      members.push_back(device->mesh_id);
  }
  for (Device *device : this->mesh_devices_)
    all.push_back(device->mesh_id);
  for (int mesh_id : replaced_by_group_command(group_id, members, all)) {
    this->sender_.command_given(mesh_id);
    this->sender_.destination(mesh_id).drop();
    Device *device = this->get_device(mesh_id);
    if (device != nullptr && device->commanded)
      this->refresh(device);
  }
}

bool AwoxMesh::set_group_(int mesh_id, int group, bool member) {
  // Group 0 and 255 are not to be touched: every device, and the empty slot
  if (mesh_id <= 0 || mesh_id >= GROUP_DESTINATION || group <= 0 || group >= 255) {
    ESP_LOGW(TAG, "Not changing group %d of device %d", group, mesh_id);
    return false;
  }
  if (!this->sender_.set_group(mesh_id, group, member)) {
    ESP_LOGW(TAG, "No connection to the mesh, the group is not changed");
    return false;
  }
  return true;
}

void AwoxMesh::restore_kept_groups(Device *device, const uint8_t *reported, size_t count) {
  std::vector<uint8_t> kept;
  for (const KeptGroup &entry : this->kept_groups_) {
    if (entry.mesh_id == device->mesh_id)
      kept.push_back(entry.group);
  }
  // A change still waiting is followed by its own question: this report is from before it (a second copy over
  // another connection, the answer to an earlier question) and must not count as a failed repair
  if (kept.empty() || this->sender_.has_group_change(device->mesh_id))
    return;
  if (this->show_running_() || this->disco_settling_) {
    // Asked again when the show is over, see publish_held_back_()
    device->groups_after_show = !groups_to_restore(kept, reported, count, 0, false).empty();
    return;
  }
  bool written = false;
  for (uint8_t group : groups_to_restore(kept, reported, count, device->group_repairs, false)) {
    ESP_LOGW(TAG, "Device %d is no longer in group %d of its keep_groups, adding it again", device->mesh_id, group);
    written = this->set_group_(device->mesh_id, group, true) || written;
  }
  if (written)
    device->group_repairs++;
}

void AwoxMesh::sync_groups() {
  for (Group *group : this->mesh_groups_)
    this->sync_and_publish_group_state(group);
}

void AwoxMesh::forget_groups(Device *device) {
  for (Group *group : this->mesh_groups_)
    group->remove_device(device);
  device->clear_groups();
}

std::vector<int> AwoxMesh::members_of_(int dest) const {
  std::vector<int> members;
  for (Group *group : this->mesh_groups_) {
    if (GROUP_DESTINATION + group->group_id == dest) {
      for (Device *device : group->get_devices())
        members.push_back(device->mesh_id);
    }
  }
  return members;
}

bool AwoxMesh::hits_disco_(int dest) const {
  if (!this->show_running_() && this->disco_before_.empty())
    return false;
  return std::find(this->show_destinations_.begin(), this->show_destinations_.end(), dest) !=
             this->show_destinations_.end() ||
         hits_any(dest, this->members_of_(dest), this->disco_members_);
}

void AwoxMesh::disco_start(int group_id) {
  this->disco_stop();
  const std::vector<int> members = this->members_of_(GROUP_DESTINATION + group_id);
  if (group_id <= 0 || members.empty()) {
    ESP_LOGW(TAG, "No device is known in group %d, no disco", group_id);
    return;
  }
  if (!this->has_other_paired_link(nullptr)) {
    ESP_LOGW(TAG, "No connection to the mesh, no disco");
    return;
  }
  this->ledfx_stop();
  this->start_show_(members, {GROUP_DESTINATION + group_id});
  this->disco_group_ = group_id;
  this->disco_.start(esphome::millis());
}

void AwoxMesh::start_show_(const std::vector<int> &members, const std::vector<int> &destinations) {
  // Still settling after the last show: its members would be forgotten
  if (this->disco_settling_)
    this->publish_held_back_();
  // Kept from before a lost link, but no longer part of the show
  for (const auto &left : take_outside(this->disco_before_, members))
    this->restore_(left.first, left.second, restoring_command(left.second));
  // A restore that has not got through is still what its device gets back, not the color it may show now
  for (const PendingRestore &pending : this->restores_pending_) {
    if (id_in_vector(pending.mesh_id, members) && !has_snapshot(this->disco_before_, pending.mesh_id))
      this->disco_before_.emplace_back(pending.mesh_id, pending.before);
  }
  this->restores_pending_.erase(std::remove_if(this->restores_pending_.begin(), this->restores_pending_.end(),
                                               [&members](const PendingRestore &pending) {
                                                 return id_in_vector(pending.mesh_id, members);
                                               }),
                                this->restores_pending_.end());
  for (int mesh_id : members) {
    // Still captured from before a lost link
    if (has_snapshot(this->disco_before_, mesh_id)) {
      this->sender_.destination(mesh_id).drop();
      continue;
    }
    Device *device = this->get_device(mesh_id);
    if (device == nullptr ||
        !worth_capturing(device->reported, device->online,
                         device->offline_since == 0 ? UINT32_MAX : esphome::millis() - device->offline_since))
      continue;
    this->disco_before_.emplace_back(mesh_id, device->shown_values());
    this->sender_.destination(mesh_id).drop();
  }
  this->disco_members_ = members;
  this->show_destinations_ = destinations;
  this->disco_settling_ = false;
}

void AwoxMesh::end_show_() {
  if (!this->show_running_())
    return;
  this->disco_.stop();
  this->ledfx_show_ = false;
  this->disco_ended_ = esphome::millis();
  this->disco_settling_ = true;
}

void AwoxMesh::disarm_ledfx_for_command_(int dest) {
  std::vector<int> devices;
  layout_members(this->ledfx_.destinations(), [this](int group) { return this->members_of_(group); }, devices);
  if (command_disarms(this->ledfx_armed_, dest, this->members_of_(dest), this->ledfx_.destinations(), devices))
    this->ledfx_armed_ = false;
}

void AwoxMesh::stop_show_for_command_() {
  if (this->ledfx_show_)
    this->ledfx_armed_ = false;
  this->end_show_();
}

void AwoxMesh::ledfx_start() {
  if (this->ledfx_armed_)
    return;
  if (this->ledfx_.destinations().empty()) {
    ESP_LOGW(TAG, "No layout, LedFx stays off");
    return;
  }
  this->disco_stop();
  this->ledfx_.reset();
  this->ledfx_armed_ = true;
}

void AwoxMesh::ledfx_stop() {
  this->ledfx_armed_ = false;
  if (!this->ledfx_show_)
    return;
  this->end_show_();
  this->restore_after_disco_(0, nullptr);
}

void AwoxMesh::set_ledfx_layout(const std::string &layout) {
  const std::vector<int> destinations = parse_layout(layout);
  if (destinations.empty())
    ESP_LOGW(TAG, "Not a layout: %s", layout.c_str());
  if (destinations == this->ledfx_.destinations())
    return;
  // The panels of the old layout get their state back
  if (this->ledfx_show_) {
    this->end_show_();
    this->restore_after_disco_(0, nullptr);
  }
  this->ledfx_.set_layout(destinations);
  if (destinations.empty())
    this->ledfx_armed_ = false;
}

void AwoxMesh::ledfx_packet(const uint8_t *data, size_t size) {
  if (this->ledfx_armed_)
    this->ledfx_.frame(data, size, esphome::millis());
}

void AwoxMesh::run_ledfx_() {
  const uint32_t now = esphome::millis();
  const bool wanted = this->ledfx_armed_ && this->ledfx_.streaming(now) && this->has_other_paired_link(nullptr);
  if (!wanted) {
    if (this->ledfx_show_) {
      this->end_show_();
      // A stream that comes back, or one without a link meanwhile, sends its colors anew
      this->ledfx_.resend();
      if (!keep_snapshot(this->ledfx_armed_, this->ledfx_.streaming(now)))
        this->restore_after_disco_(0, nullptr);
    }
    return;
  }
  if (!this->ledfx_show_) {
    std::vector<int> members;
    if (!layout_members(this->ledfx_.destinations(), [this](int group) { return this->members_of_(group); }, members)) {
      ESP_LOGW(TAG, "No layout, or no device is known for one of its groups: LedFx is switched off");
      this->ledfx_armed_ = false;
      return;
    }
    this->start_show_(members, this->ledfx_.destinations());
    this->ledfx_show_ = true;
  }
  int dest;
  uint8_t red, green, blue;
  if (this->ledfx_.next(now, dest, red, green, blue))
    this->send_show_color_(dest, red, green, blue);
}

void AwoxMesh::send_show_color_(int dest, uint8_t red, uint8_t green, uint8_t blue) {
  for (auto *connection : this->connections_) {
    if (connection->is_paired_link()) {
      // Past the pause between commands: those keep their turn
      connection->write_command(C_COLOR, {0x04, static_cast<char>(red), static_cast<char>(green),
                                          static_cast<char>(blue)},
                                dest);
      return;
    }
  }
}

void AwoxMesh::restore_after_disco_(int dest, const Command *command) {
  // Without a link the wishes would run out: keep what to restore until there is one
  if (this->show_running_() || !this->has_other_paired_link(nullptr))
    return;
  std::vector<std::pair<int, ReportValues>> before;
  before.swap(this->disco_before_);
  const std::vector<int> members = this->members_of_(dest);
  for (const auto &member : before) {
    Command restore = restoring_command(member.second);
    ReportValues wanted = member.second;
    if (command != nullptr && hits_any(dest, members, {member.first})) {
      restore = on_top_of(restore, *command);
      wanted = apply_command(wanted, *command);
    }
    this->restore_(member.first, wanted, restore);
  }
}

void AwoxMesh::restore_(int mesh_id, const ReportValues &before, const Command &command, uint8_t tries) {
  Device *device = this->get_device(mesh_id);
  if (device == nullptr)
    return;
  this->restores_pending_.erase(std::remove_if(this->restores_pending_.begin(), this->restores_pending_.end(),
                                               [mesh_id](const PendingRestore &pending) {
                                                 return pending.mesh_id == mesh_id;
                                               }),
                                this->restores_pending_.end());
  PendingRestore pending{mesh_id, before, tries};
  seen_before_restoring(pending, device->reported, device->reported_values);
  this->restores_pending_.push_back(pending);
  this->sender_.command_given(mesh_id);
  this->sender_.destination(mesh_id).restore(command, esphome::millis());
  device->commanded = true;
  this->refresh(device);
}

void AwoxMesh::publish_held_back_() {
  this->disco_settling_ = false;
  // Groups of keep_groups that were missing during the show: its report is asked for again
  for (Device *device : this->mesh_devices_) {
    if (device->groups_after_show) {
      device->groups_after_show = false;
      device->groups_known = false;
      device->info_requests = 0;
    }
  }
  // A copy: publishing runs automations, which may start a show again
  const std::vector<int> members = this->disco_members_;
  for (int mesh_id : members) {
    Device *device = this->get_device(mesh_id);
    if (device != nullptr && (device->reported || device->commanded)) {
      this->publish_state(device);
      // Held back, not changed: nothing came online
      this->on_availability_changed(device, false);
    }
  }
}

void AwoxMesh::run_disco_() {
  const uint32_t now = esphome::millis();
  // Long enough for the reports of the last colors
  if (this->disco_settling_ && now - this->disco_ended_ >= 1000) {
    this->publish_held_back_();
    if (this->disco_before_.empty() && !this->show_running_())
      this->disco_members_.clear();
  }
  if (!this->disco_.running()) {
    if (!this->ledfx_show_ && !this->disco_before_.empty() &&
        !keep_snapshot(this->ledfx_armed_, this->ledfx_.streaming(now)))
      this->restore_after_disco_(0, nullptr);
    return;
  }
  if (this->disco_.expired(now) || !this->has_other_paired_link(nullptr)) {
    this->disco_stop();
    return;
  }
  uint8_t red, green, blue;
  if (this->disco_.next(now, red, green, blue))
    this->send_show_color_(GROUP_DESTINATION + this->disco_group_, red, green, blue);
}

void AwoxMesh::scene_(int dest, int scene, bool store) {
  if (scene < 0 || scene > 255) {
    ESP_LOGW(TAG, "Scene numbers are 0 to 255, not %d", scene);
    return;
  }
  if (dest <= 0 || dest > BROADCAST_DESTINATION) {
    ESP_LOGW(TAG, "%d is no device or group, scene %d is ignored", dest, scene);
    return;
  }
  if (!store)
    this->disarm_ledfx_for_command_(dest);
  if (this->hits_disco_(dest)) {
    this->stop_show_for_command_();
    // A store would save a color of the disco
    if (store) {
      this->restore_after_disco_(0, nullptr);
      ESP_LOGW(TAG, "Scene %d is not stored: the disco was running", scene);
      return;
    }
    this->restore_after_disco_(0, nullptr);
  }
  if (!this->sender_.set_scene(dest, scene, store)) {
    ESP_LOGW(TAG, "No connection to the mesh, scene %d is ignored", scene);
    return;
  }
  if (store)
    return;
  // The scene is what counts from here on, also over a restore just given for stopping the show
  this->forget_pending_restores_(dest);
  if (dest >= GROUP_DESTINATION) {
    this->drop_group_members_(dest);
    return;
  }
  Device *device = this->get_device(dest);
  if (device != nullptr && device->commanded)
    this->refresh(device);
}

void AwoxMesh::command_group(int dest, const Command &command) {
  const int group_id = dest - GROUP_DESTINATION;
  Group *group = nullptr;
  for (Group *candidate : this->mesh_groups_) {
    if (candidate->group_id == group_id)
      group = candidate;
  }

  this->drop_group_members_(dest);

  this->sender_.command_given(dest);
  if (dest != GROUP_DESTINATION)
    this->sender_.command_overlaps(GROUP_DESTINATION);
  this->sender_.destination(dest).command(command, esphome::millis());
  if (group == nullptr)
    return;

  group->set_shown(apply_command(group->shown_values(), command));
  group->command_pending = true;
  group->command_time = esphome::millis();
  this->publish_state(group);
}

void AwoxMesh::request_device_info(Device *device) {
  device->device_info_requested = esphome::millis();
  // Only count requests that can go out
  if (!this->has_other_paired_link(nullptr))
    return;
  if (device->info_requests < 255)
    device->info_requests++;
  this->sender_.request(device->mesh_id, Request::DEVICE_INFO);
  this->sender_.request(device->mesh_id, Request::GROUPS);
}

void AwoxMesh::request_power_measurement(Device *device) {
  this->sender_.request(device->mesh_id, Request::POWER_MEASUREMENT);
}

void AwoxMesh::publish_power_measurement(Device *device) {
  if (device->entity != nullptr)
    device->entity->publish_power_measurement(device->power, device->voltage);
}

}  // namespace awox_mesh
}  // namespace esphome

#endif
