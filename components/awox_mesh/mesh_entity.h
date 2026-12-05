#pragma once

#ifdef USE_ESP32

#include "esphome/core/defines.h"
#include "mesh_info.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

namespace esphome {
namespace awox_mesh {

class AwoxMesh;
class MeshDestination;

/// An ESPHome entity (light or switch) bound to one mesh device or group.
class MeshEntity {
 public:
  MeshEntity(AwoxMesh *mesh, int dest) : mesh_(mesh), dest_(dest) {}

  int get_dest() const { return this->dest_; }

  /// Called by the hub once the mesh has reported the device or group this entity controls.
  void set_destination(MeshDestination *destination) { this->destination_ = destination; }

  /// Publish the state last reported by the mesh on the entity, for every connected client.
  virtual void publish_mesh_state() = 0;

  /// True when power or voltage sensors are configured, so the hub polls the plug for them.
  virtual bool has_power_measurement() const { return false; }
  virtual void publish_power_measurement(float power, float voltage) {}

#ifdef USE_TEXT_SENSOR
  void set_info_sensor(size_t info, text_sensor::TextSensor *sensor) { this->info_sensors_[info] = sensor; }
#endif
  // Whether this entity shows that piece of information
  bool wants_info(Info info) const {
#ifdef USE_TEXT_SENSOR
    return this->info_sensors_[static_cast<size_t>(info)] != nullptr;
#else
    return false;
#endif
  }
  void publish_info(Info info, const std::string &value) {
#ifdef USE_TEXT_SENSOR
    auto *sensor = this->info_sensors_[static_cast<size_t>(info)];
    if (sensor != nullptr && (!sensor->has_state() || sensor->state != value))
      sensor->publish_state(value);
#endif
  }

#ifdef USE_NUMBER
  void set_duration_number(bool fade, number::Number *number) { this->duration_numbers_[fade ? 1 : 0] = number; }
#endif
  bool has_duration_number(bool fade) const {
#ifdef USE_NUMBER
    return this->duration_numbers_[fade ? 1 : 0] != nullptr;
#else
    return false;
#endif
  }
  void publish_duration(bool fade, uint32_t milliseconds) {
#ifdef USE_NUMBER
    if (this->has_duration_number(fade))
      this->duration_numbers_[fade ? 1 : 0]->publish_state(milliseconds);
#endif
  }

#ifdef USE_SENSOR
  void set_signal_sensor(sensor::Sensor *sensor) { this->signal_sensor_ = sensor; }
#endif
  bool wants_signal() const {
#ifdef USE_SENSOR
    return this->signal_sensor_ != nullptr;
#else
    return false;
#endif
  }
  void publish_signal(int rssi) {
#ifdef USE_SENSOR
    if (this->signal_sensor_ != nullptr)
      this->signal_sensor_->publish_state(rssi);
#endif
  }

#ifdef USE_BINARY_SENSOR
  void set_online_sensor(binary_sensor::BinarySensor *sensor) { this->online_sensor_ = sensor; }
#endif
  void publish_online(bool online) {
#ifdef USE_BINARY_SENSOR
    if (this->online_sensor_ != nullptr)
      this->online_sensor_->publish_state(online);
#endif
  }

 protected:
  AwoxMesh *const mesh_;
  const int dest_;
  MeshDestination *destination_{nullptr};
#ifdef USE_NUMBER
  number::Number *duration_numbers_[2]{};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *info_sensors_[INFO_COUNT]{};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *signal_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *online_sensor_{nullptr};
#endif
};

}  // namespace awox_mesh
}  // namespace esphome

#endif
