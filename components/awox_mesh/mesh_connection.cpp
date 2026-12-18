#include <cstring>
#include <bitset>
#include <algorithm>
#include <math.h>
#include "mesh_connection.h"
#include "awox_mesh.h"
#include "mesh_rules.h"
#include "helpers.h"
#include "group.h"
#include "aes/esp_aes.h"
#include <esp_random.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome {
namespace awox_mesh {

static const char *const TAG = "awox.connection";

/** \fn static std::string encrypt(std::string key, std::string data)
 *  \brief Encrypts a n x 16-byte data string with a 16-byte key, using AES encryption.
 *  \param key : 16-byte encryption key.
 *  \param data : n x 16-byte data string
 *  \returns the encrypted data string.
 */
static std::string encrypt(std::string key, std::string data) {
  // ESP_LOGD(TAG, "encrypt [key: %s, data: %s] data length [%u]", string_as_binary_string(key).c_str(),
  //          string_as_binary_string(data).c_str(), data.size());

  std::reverse(key.begin(), key.end());
  std::reverse(data.begin(), data.end());

  unsigned char buffer[16];

  esp_aes_context aes;
  esp_aes_init(&aes);
  esp_aes_setkey(&aes, (const unsigned char *) key.c_str(), key.size() * 8);
  esp_aes_crypt_ecb(&aes, 1, (const unsigned char *) data.c_str(), buffer);
  esp_aes_free(&aes);

  std::string result = std::string((char *) buffer, 16);

  std::reverse(result.begin(), result.end());
  // ESP_LOGD(TAG, "encrypted [%s]", string_as_binary_string(result).c_str());

  return result;
}

void MeshConnection::connect_to(FoundDevice *found_device) {
  this->set_address(found_device->device.address_uint64());
  this->set_state(esp32_ble_tracker::ClientState::IDLE);
  this->found_device = found_device;
  this->found_device->connected = true;

  this->set_auto_connect(true);
  this->parse_device(found_device->device);
  if (this->found_device->mesh_id) {
    this->add_mesh_id(this->found_device->mesh_id);
  }
}

void MeshConnection::on_disconnect_complete(esp_err_t reason) {
  ESP_LOGD(TAG, "[%u] [%s] Disconnected, reason %d", this->connection_index_, this->address_str_, reason);
  this->set_address(0);
}

void MeshConnection::set_address(uint64_t address) {
  // BLEClientBase::parse_device() sets the same address again while connecting, keep the device then
  if (this->found_device != nullptr && this->found_device->device.address_uint64() != address) {
    // A device that never got to pairing, or whose link did not last, is left alone for a while: others get their turn
    if (address == 0) {
      this->found_device->failures = failures_after_link(this->found_device->failures, this->mesh_paired_,
                                                         esphome::millis() - this->paired_at_);
      if (this->found_device->failures > 0)
        this->found_device->failed_at = esphome::millis();
    }
    this->found_device->connected = false;
    this->found_device = nullptr;
  }

  if (address == 0) {
    this->mesh_paired_ = false;
    this->status_wanted_ = false;
    this->time_wanted_ = false;
    for (size_t i = 0; i < INFO_COUNT; i++) {
      this->info_handles_[i] = 0;
      this->node_info[i].clear();
    }
    this->disconnect_callback();

    this->release_linked_mesh_ids();
  }

  this->clear_linked_mesh_ids();

  BLEClientBase::set_address(address);

  if (address == 0) {
    this->reverse_address = "";
  } else {
    unsigned char buf[6];
    buf[0] = (address >> 0) & 0xff;
    buf[1] = (address >> 8) & 0xff;
    buf[2] = (address >> 16) & 0xff;
    buf[3] = (address >> 24) & 0xff;
    buf[4] = (address >> 32) & 0xff;
    buf[5] = (address >> 40) & 0xff;

    this->reverse_address = std::string((char *) buf, 6);
  }
}

void MeshConnection::release_linked_mesh_ids(bool keep_shared) {
  // Mark the linked devices offline. After a lost link, another connection having a device linked is no proof that it
  // is still there, it may only not have heard that it is gone. With keep_shared the hub drops a working link itself,
  // which says nothing about the devices, so those still linked elsewhere stay online.
  std::vector<int> elsewhere;
  for (int mesh_id : this->linked_mesh_ids_) {
    if (this->mesh_->linked_by_other_connection(mesh_id, this))
      elsewhere.push_back(mesh_id);
  }
  bool marked_offline = false;
  for (int mesh_id : devices_lost(this->linked_mesh_ids_, elsewhere, keep_shared)) {
    Device *device = this->mesh_->get_device(mesh_id);
    if (device != nullptr) {
      marked_offline = true;
      // Already offline: nothing to tell again
      if (!device->online)
        continue;
      device->offline_since = esphome::millis();
      device->online = false;
      this->mesh_->on_availability_changed(device);
    }
  }
  this->clear_linked_mesh_ids();

  // A reply brings back the devices another connection reaches
  if (marked_offline)
    this->mesh_->request_status_from_other_connections(this);
}

void MeshConnection::loop() {
  esp32_ble_client::BLEClientBase::loop();

  // A link whose pairing never answers would hold the slot and never send anything
  if (!this->mesh_paired_ && this->state() == esp32_ble_tracker::ClientState::ESTABLISHED) {
    if (this->unpaired_since_ == 0) {
      this->unpaired_since_ = esphome::millis();
    } else if (esphome::millis() - this->unpaired_since_ > this->pairing_timeout_) {
      ESP_LOGW(TAG, "[%u] [%s] Not paired in time, disconnecting", this->connection_index_, this->address_str_);
      this->unpaired_since_ = 0;
      this->disconnect();
    }
  } else {
    this->unpaired_since_ = 0;
  }

  // The app sends the time to all devices right after pairing
  if (this->time_wanted_ && this->ready_to_send()) {
    std::string data;
    if (this->mesh_->time_packet_data(data)) {
      this->time_wanted_ = false;
      this->send({BROADCAST_DESTINATION, COMMAND_SET_TIME, data});
    }
  }

  // Many devices can go offline at once, one request answers for all of them
  // It keeps the same pause as the packets of the sender
  if (this->status_wanted_ && this->mesh_paired_ && this->connected()) {
    const uint32_t now = esphome::millis();
    if (now - this->status_requested_at_ >= STATUS_REQUEST_INTERVAL_MS &&
        now - this->last_send_command > this->command_debounce_time) {
      this->status_wanted_ = false;
      this->status_requested_at_ = now;
      this->last_send_command = now;
      this->request_status();
    }
  }
}

bool MeshConnection::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                         esp_ble_gattc_cb_param_t *param) {
  ESP_LOGVV(TAG, "[%u] [%s] gattc_event_handler: event=%d gattc_if=%d", this->connection_index_,
            this->address_str_, event, gattc_if);

  if (!esp32_ble_client::BLEClientBase::gattc_event_handler(event, gattc_if, param))
    return false;

  // ESP_LOGD(TAG, "gattc_event_handler");

  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT: {
      // Keep the address until ESPHome is done with the link, see on_disconnect_complete(). A failed connect
      // reports DISCONNECT_EVT before OPEN_EVT, and ESPHome ignores an OPEN_EVT for another address.
      ESP_LOGD(TAG, "[%u] [%s] ESP_GATTC_DISCONNECT_EVT, reason %d", this->connection_index_,
               this->address_str_, param->disconnect.reason);
      break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT:
    case ESP_GATTC_OPEN_EVT: {
      // A failed connect has no link to close, so on_disconnect_complete() is not called
      if (event == ESP_GATTC_OPEN_EVT && param->open.status != ESP_GATT_OK &&
          param->open.status != ESP_GATT_ALREADY_OPEN) {
        this->set_address(0);
        break;
      }
      if (this->state() == esp32_ble_tracker::ClientState::ESTABLISHED) {
        ESP_LOGI(TAG, "Connected....");
        this->setup_connection();
      }
      break;
    }

    case ESP_GATTC_NOTIFY_EVT: {
      if (param->notify.conn_id != this->conn_id_) {
        ESP_LOGW(TAG, "Notification received from different connection, skipped");
        break;
      }
      if (param->notify.handle != this->notification_char->handle) {
        ESP_LOGW(TAG, "Unknown notification received from handle %d: %s", param->notify.handle,
                 string_as_hex_string(std::string((char *) param->notify.value, param->notify.value_len)).c_str());
        break;
      }
      // decrypt_packet() and handle_packet() read up to byte 19 of a mesh packet
      // The keystream is 16 bytes, a mesh packet is 20
      if (param->notify.value_len < 20 || param->notify.value_len > 23) {
        ESP_LOGW(TAG, "[%u] [%s] Mesh notification of %u bytes, ignored", this->connection_index_,
                 this->address_str_, param->notify.value_len);
        break;
      }
      // Without the session key the packet decrypts to noise, which would be read as a report of some device
      if (!this->mesh_paired_)
        break;
      std::string notification = std::string((char *) param->notify.value, param->notify.value_len);
      std::string packet = this->decrypt_packet(notification);
      ESP_LOGV(TAG, "Notification received: %s", string_as_hex_string(packet).c_str());
      this->handle_packet(packet);
      break;
    }

    // The write that switches notifications on is one of a descriptor
    case ESP_GATTC_WRITE_DESCR_EVT:
    case ESP_GATTC_WRITE_CHAR_EVT: {
      // Writes with response: the only sign that the node did not take the pairing, the report switch or a command
      if (param->write.conn_id == this->get_conn_id() && param->write.status != ESP_GATT_OK)
        ESP_LOGW(TAG, "[%u] [%s] Write to handle %d rejected, status=%d", this->connection_index_, this->address_str_,
                 param->write.handle, param->write.status);
      break;
    }

    case ESP_GATTC_READ_CHAR_EVT: {
      if (param->read.conn_id != this->get_conn_id())
        break;
      if (this->pair_char == nullptr || param->read.handle != this->pair_char->handle) {
        for (size_t i = 0; i < INFO_COUNT; i++) {
          if (param->read.status == ESP_GATT_OK && this->info_handles_[i] == param->read.handle) {
            std::string value((const char *) param->read.value, param->read.value_len);
            // Zero terminated strings
            this->node_info[i] = value.substr(0, value.find('\0'));
          }
        }
        break;
      }
      if (param->read.status != ESP_GATT_OK) {
        ESP_LOGW(TAG, "Error reading char at handle %d, status=%d", param->read.handle, param->read.status);
        // Without the pairing answer the link is useless
        if (this->connected() && this->pair_char != nullptr && param->read.handle == this->pair_char->handle)
          this->disconnect();
        break;
      }
      if (param->read.handle == this->pair_char->handle) {
        // A successful response is 0x0d followed by the device's 8 byte random key
        if (param->read.value_len >= 9 && param->read.value[0] == 0xd) {
          ESP_LOGI(TAG, "Response OK, let's go");
          this->generate_session_key(this->random_key, std::string((char *) param->read.value + 1, 8));
          // Packets can only be encrypted from here on
          this->mesh_paired_ = true;
          // Whether the attempt counts as a good one is decided when the link ends, see set_address()
          this->paired_at_ = esphome::millis();

          ESP_LOGD(TAG, "[%u] [%s] session key generated", this->get_conn_id(), this->address_str_);

          // As the app does after pairing: one byte to the status characteristic makes the node send its reports
          {
            uint8_t enable = 0x01;
            this->notification_char->write_value(&enable, sizeof(enable), ESP_GATT_WRITE_TYPE_RSP);
            // The next packet keeps the pause after it
            this->last_send_command = esphome::millis();
          }

          this->time_wanted_ = true;
          this->read_node_info_();
          // The mesh asks for the status when the first link comes up, a further one has to ask itself
          this->status_wanted_ = this->mesh_->has_other_paired_link(this);

          break;
        } else if (param->read.value_len >= 1 && param->read.value[0] == 0xe) {
          ESP_LOGE(TAG, "Device authentication error: known mesh credentials are not excepted by the device. Did you "
                        "re-pair them to your Awox app with a different account?");
        } else {
          ESP_LOGE(TAG, "Unexpected pair value");
        }

        ESP_LOGI(TAG, "[%u] [%s] response %s", this->get_conn_id(), this->address_str_,
                 string_as_hex_string(std::string((char *) param->read.value, param->read.value_len)).c_str());
        this->disconnect();
      }
      break;
    }

    default:
      break;
  }

  return true;
}

void MeshConnection::setup_connection() {
  // A new link has no session key yet, whatever the previous one had
  this->mesh_paired_ = false;
  this->unpaired_since_ = 0;
  // The status request of a further link is decided once it has paired
  this->status_wanted_ = false;
  this->notification_char = this->get_characteristic(esp32_ble_tracker::ESPBTUUID::from_raw(uuid_info_service),
                                                     esp32_ble_tracker::ESPBTUUID::from_raw(uuid_notification_char));
  this->command_char = this->get_characteristic(esp32_ble_tracker::ESPBTUUID::from_raw(uuid_info_service),
                                                esp32_ble_tracker::ESPBTUUID::from_raw(uuid_command_char));
  this->pair_char = this->get_characteristic(esp32_ble_tracker::ESPBTUUID::from_raw(uuid_info_service),
                                             esp32_ble_tracker::ESPBTUUID::from_raw(uuid_pair_char));

  if (this->notification_char == nullptr) {
    ESP_LOGW(TAG, "[%u] [%s] No BLE Notification character found", this->get_conn_id(), this->address_str_);
    this->disconnect();
    return;
  }

  if (this->command_char == nullptr) {
    ESP_LOGW(TAG, "[%u] [%s] No BLE Command character found", this->get_conn_id(), this->address_str_);
    this->disconnect();
    return;
  }

  if (this->pair_char == nullptr) {
    ESP_LOGW(TAG, "[%u] [%s] No BLE Pair character found", this->get_conn_id(), this->address_str_);
    this->disconnect();
    return;
  }

  unsigned char key[8];
  esp_fill_random(key, 8);
  this->random_key = std::string((char *) key, 8);
  std::string enc_data = this->key_encrypt(this->random_key);
  std::string packet = '\x0c' + this->random_key + enc_data.substr(0, 8);
  this->pair_char->write_value((uint8_t *) packet.data(), packet.size(), ESP_GATT_WRITE_TYPE_RSP);

  esp_err_t status = esp_ble_gattc_read_char(this->get_gattc_if(), this->get_conn_id(), this->pair_char->handle,
                                             ESP_GATT_AUTH_REQ_NONE);

  if (status != ESP_OK) {
    ESP_LOGW(TAG, "[%u] [%s] esp_ble_gattc_read_char failed, error=%d", this->get_conn_id(), this->address_str_,
             status);
    this->disconnect();
    return;
  }

  ESP_LOGD(TAG, "Listen for notifications");
  status =
      esp_ble_gattc_register_for_notify(this->get_gattc_if(), this->get_remote_bda(), this->notification_char->handle);
  if (status) {
    ESP_LOGW(TAG, "[%u] [%s] esp_ble_gattc_register_for_notify failed, status=%d", this->get_conn_id(),
             this->address_str_, status);
    this->disconnect();
    return;
  }

  // todo; set connection state and trigger mesh to publish this
  this->mesh_->publish_connected();
}

std::string MeshConnection::combine_name_and_password() const {
  std::string data;
  ESP_LOGD(TAG, "combine mesh name + password, name: %s", this->mesh_name.c_str());
  std::string mesh_name = this->mesh_name;
  std::string mesh_password = this->mesh_password;
  mesh_name.append(16 - mesh_name.size(), 0);
  mesh_password.append(16 - mesh_password.size(), 0);

  for (int i = 0; i < 16; i++) {
    data.push_back(mesh_name[i] ^ mesh_password[i]);
  }

  return data;
}

void MeshConnection::generate_session_key(const std::string &data1, const std::string &data2) {
  std::string key = this->combine_name_and_password();

  this->session_key = encrypt(key, data1.substr(0, 8) + data2.substr(0, 8));
}

std::string MeshConnection::key_encrypt(std::string &key) const {
  std::string data = this->combine_name_and_password();
  std::string result;
  std::string e_key = key;
  e_key.append(16 - e_key.size(), 0);

  return encrypt(e_key, data);
}

std::string MeshConnection::encrypt_packet(std::string &packet) const {
  std::string auth_nonce = this->reverse_address.substr(0, 4) + '\1' + packet.substr(0, 3) + '\x0f';
  auth_nonce.append(7, 0);
  std::string authenticator;

  authenticator = encrypt(this->session_key, auth_nonce);

  for (int i = 0; i < 15; i++)
    authenticator[i] ^= packet[i + 5];

  std::string mac;

  mac = encrypt(this->session_key, authenticator);

  for (int i = 0; i < 2; i++)
    packet[i + 3] = mac[i];

  std::string iv = '\0' + this->reverse_address.substr(0, 4) + '\1' + packet.substr(0, 3);
  iv.append(7, 0);

  std::string buffer;
  buffer = encrypt(this->session_key, iv);

  for (int i = 0; i < 15; i++)
    packet[i + 5] ^= buffer[i];

  return packet;
}

// The caller makes sure the packet is 20 to 23 bytes: the keystream covers bytes 7 to 22
std::string MeshConnection::decrypt_packet(std::string &packet) const {
  std::string iv = '\0' + this->reverse_address.substr(0, 3) + packet.substr(0, 5);
  iv.append(7, 0);

  std::string result;

  result = encrypt(this->session_key, iv);

  for (int i = 0; i < packet.size() - 7; i++)
    packet[i + 7] ^= result[i];

  return packet;
}

void MeshConnection::set_disconnect_callback(std::function<void()> &&f) { this->disconnect_callback = std::move(f); }

void MeshConnection::handle_packet(std::string &packet) {
  const Report report = decode_report(reinterpret_cast<const uint8_t *>(packet.data()), packet.size());
  const int mesh_id = report.mesh_id;
  const ReportValues &values = report.values;
  Device *device;

  switch (report.kind) {
    case ReportKind::ONLINE_STATUS:
    case ReportKind::STATUS:
      ESP_LOGD(TAG,
               "%s report: mesh: %d, on: %d, color_mode: %d, sequence_mode: %d, candle_mode: %d, w_b: %d, temp: %d, "
               "c_b: %d, rgb: %02X%02X%02X, mode: %d %s",
               report.kind == ReportKind::STATUS ? "status" : "online status", mesh_id, values.state, values.color_mode,
               values.sequence_mode, values.candle_mode, values.white_brightness, values.temperature,
               values.color_brightness, values.red, values.green, values.blue, report.mode,
               std::bitset<8>(report.mode).to_string().c_str());
      break;

    case ReportKind::POWER:
      device = this->mesh_->get_device(mesh_id);
      if (device == nullptr) {
        ESP_LOGD(TAG, "Power report for device [%u] ignored: device not known", mesh_id);
        return;
      }
      device->voltage = static_cast<float>(report.voltage_raw) / 10.0f;
      device->power = static_cast<float>(report.power_raw) / 10.0f;
      ESP_LOGD(TAG, "Power report, dev [%u]: %.1f V, %.1f W", mesh_id, device->voltage, device->power);
      this->mesh_->publish_power_measurement(device);
      return;

    case ReportKind::MAC:
    case ReportKind::DEVICE_INFO:
      device = this->mesh_->get_device(mesh_id);
      if (device == nullptr) {
        ESP_LOGD(TAG, "%s report, dev [%u] ignored. MeshID not part of allowed_mesh_ids",
                 report.kind == ReportKind::MAC ? "MAC" : "Device info", mesh_id);
        return;
      }
      device->product_id = report.product_id;
      device->set_address(report.mac[0], report.mac[1], report.mac[2], report.mac[3]);
      ESP_LOGD(TAG, "%s report, dev [%u]: productID: 0x%02X mac: %s",
               report.kind == ReportKind::MAC ? "MAC" : "Device info", mesh_id, device->product_id,
               device->address_str().c_str());
      this->mesh_->on_device_identified(device);
      return;

    case ReportKind::GROUPS:
      device = this->mesh_->get_device(mesh_id);
      if (device == nullptr) {
        ESP_LOGD(TAG, "Group report, dev [%u] ignored. MeshID not part of allowed_mesh_ids", mesh_id);
        return;
      }
      // Before restore_kept_groups() below, which takes it back while an answer is still awaited
      device->groups_known = true;
      this->mesh_->forget_groups(device);
      this->mesh_->set_info(device, Info::GROUPS, format_groups(report.groups, report.group_count));
      for (size_t i = 0; i < report.group_count; i++) {
        ESP_LOGD(TAG, "Group report, dev [%u] %d", mesh_id, report.groups[i]);
        this->mesh_->get_group(report.groups[i], device);
      }
      // Also the groups it has left
      this->mesh_->sync_groups();
      this->mesh_->restore_kept_groups(device, report.groups, report.group_count);
      return;

    case ReportKind::COLOR_DURATION:
    case ReportKind::FADE_DURATION:
    case ReportKind::SCHEDULES:
    case ReportKind::CLOCK:
      device = this->mesh_->get_device(mesh_id);
      if (device == nullptr)
        return;
      if (report.kind == ReportKind::CLOCK) {
        this->mesh_->set_info(
            device, Info::CLOCK,
            format_clock(report.year, report.month, report.day, report.hour, report.minute, report.second));
      } else if (report.kind == ReportKind::SCHEDULES) {
        this->mesh_->on_schedule(device, report.raw, sizeof(report.raw));
      } else {
        this->mesh_->on_duration(device, report.kind == ReportKind::FADE_DURATION, report.duration);
      }
      return;

    case ReportKind::UNKNOWN:
      ESP_LOGW(TAG, "Unknown report, dev [%u]: command %02X => %s", mesh_id, static_cast<unsigned char>(packet[7]),
               string_as_hex_string(packet).c_str());
      return;
  }

  const bool online = report.online;
  device = this->mesh_->get_device(mesh_id);
  if (device == nullptr) {
    ESP_LOGD(TAG, "Report, dev [%u] ignored. MeshID not part of allowed_mesh_ids", mesh_id);
    return;
  }

  if (online) {
    this->add_mesh_id(mesh_id);
  } else {
    this->remove_mesh_id(mesh_id);
  }

  bool online_changed = false;

  if (device->online != online) {
    online_changed = true;
  }

  if (device->online && !online)
    device->offline_since = esphome::millis();
  device->online = online;
  // An offline report carries an arbitrary state (seen: "on" right after an "off" command), keep the last one.
  if (online)
    this->mesh_->on_online_report(device, values);

  device->last_online = esphome::millis();

  ESP_LOGI(TAG, "%s", device->state_as_string().c_str());
  // Without an online report or a command there is only the default state, which must not be shown as real
  if (device->reported || device->commanded) {
    this->mesh_->publish_state(device);
  }

  if (online_changed) {
    this->mesh_->on_availability_changed(device);
  }

  // Another connection may still reach the device, or only has not heard that it is gone: ask instead of guessing.
  // A reply brings it back, without one it stays offline.
  if (!online && this->mesh_->linked_by_other_connection(mesh_id, this))
    this->mesh_->request_status_from_other_connections(this);
}

int MeshConnection::mesh_id() {
  if (this->found_device != nullptr) {
    return this->found_device->mesh_id;
  }

  return 0;
}

bool MeshConnection::mesh_id_linked(int mesh_id) {
  std::vector<int>::iterator position =
      std::find(this->linked_mesh_ids_.begin(), this->linked_mesh_ids_.end(), mesh_id);

  return position != this->linked_mesh_ids_.end();
}

void MeshConnection::add_mesh_id(int mesh_id) {
  if (!this->mesh_id_linked(mesh_id)) {
    this->linked_mesh_ids_.push_back(mesh_id);
    sort(this->linked_mesh_ids_.begin(), this->linked_mesh_ids_.end());
  }
}

void MeshConnection::remove_mesh_id(int mesh_id) {
  this->linked_mesh_ids_.erase(std::remove(this->linked_mesh_ids_.begin(), this->linked_mesh_ids_.end(), mesh_id),
                               this->linked_mesh_ids_.end());
}

void MeshConnection::clear_linked_mesh_ids() { this->linked_mesh_ids_.clear(); }

std::string MeshConnection::build_packet(int dest, int command, const std::string &data) {
  /* Telink mesh packets take the following form:
 bytes 0-2   : packet counter
 bytes 3-4   : check bytes, set by encrypt_packet()
 bytes 5-6   : mesh ID
 bytes 7     : command code
 bytes 8-9   : vendor code
 bytes 10-20 : command data

All multi-byte elements are in little-endian form.
Packet counter runs between 1 and 0xffffff, as in the app.
*/
  ESP_LOGV(TAG, "command: %d, data: %s, dest: %d", command, string_as_hex_string(data).c_str(), dest);
  std::string packet;
  packet.resize(20, 0);
  packet[0] = this->packet_count & 0xff;
  packet[1] = (this->packet_count >> 8) & 0xff;
  packet[2] = (this->packet_count >> 16) & 0xff;
  this->packet_count = next_sequence(this->packet_count);
  packet[5] = dest & 0xff;
  packet[6] = (dest >> 8) & 0xff;
  packet[7] = command & 0xff;
  packet[8] = 0x60;  // this->vendor & 0xff;
  packet[9] = 0x01;  //(this->vendor >> 8) & 0xff;
  for (int i = 0; i < data.size(); i++)
    packet[i + 10] = data[i];

  // ESP_LOGI(TAG, "[%u] [%s] packet (packet_count+dest+command) %s", this->get_conn_id(), this->address_str_.c_str(),
  //          string_as_binary_string(packet).c_str());

  std::string enc_packet = this->encrypt_packet(packet);

  return enc_packet;
}

void MeshConnection::read_node_info_() {
  static const std::pair<Info, uint16_t> CHARACTERISTICS[] = {
      {Info::MODEL, 0x2A24}, {Info::FIRMWARE, 0x2A26}, {Info::HARDWARE, 0x2A27}, {Info::MANUFACTURER, 0x2A29}};
  for (const auto &entry : CHARACTERISTICS) {
    auto *characteristic = this->get_characteristic(esp32_ble_tracker::ESPBTUUID::from_uint16(0x180A),
                                                    esp32_ble_tracker::ESPBTUUID::from_uint16(entry.second));
    if (characteristic == nullptr)
      continue;
    this->info_handles_[static_cast<size_t>(entry.first)] = characteristic->handle;
    esp_ble_gattc_read_char(this->get_gattc_if(), this->get_conn_id(), characteristic->handle, ESP_GATT_AUTH_REQ_NONE);
  }
}

bool MeshConnection::ready_to_send() {
  return this->is_paired_link() && esphome::millis() - this->last_send_command > this->command_debounce_time;
}

void MeshConnection::send(const Packet &packet) {
  this->last_send_command = esphome::millis();
  this->write_command(packet.command, packet.data, packet.dest);
}

// With response, as the app writes. It only says that the connected node got the packet, the mesh confirms nothing.
void MeshConnection::write_command(int command, const std::string &data, int dest) {
  ESP_LOGD(TAG, "[%u] [%s] [%u] write_command packet %02X => %s", this->get_conn_id(), this->address_str_, dest,
           command, string_as_hex_string(data).c_str());
  std::string packet = this->build_packet(dest, command, data);
  this->command_char->write_value((uint8_t *) packet.data(), packet.size(), ESP_GATT_WRITE_TYPE_RSP);
}

void MeshConnection::request_status() {
  if (this->connected()) {
    ESP_LOGD(TAG, "[%u] [%s] request status update", this->get_conn_id(), this->address_str_);
    this->write_command(C_REQUEST_STATUS, {0x10}, BROADCAST_DESTINATION);
  }
}

}  // namespace awox_mesh
}  // namespace esphome
