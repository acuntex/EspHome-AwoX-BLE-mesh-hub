#include "esphome/core/defines.h"

#ifdef USE_ESP32
#ifdef USE_SWITCH

#include "awox_mesh_switch.h"
#include "awox_mesh.h"

#include "esphome/core/log.h"

namespace esphome {
namespace awox_mesh {

static const char *const TAG = "awox.switch";

void AwoxMeshSwitch::write_state(bool state) {
  if (!this->mesh_->started())
    return;
  Command command;
  command.has_power = true;
  command.power = state;
  this->synced_ = true;
  // The mesh first: an automation on the published state may give a newer command
  this->mesh_->command(this->dest_, command);
  this->publish_state(this->destination_ != nullptr ? this->destination_->state : state);
}

void AwoxMeshSwitch::publish_mesh_state() {
  if (this->destination_ == nullptr)
    return;
  if (this->synced_ && this->state == this->destination_->state)
    return;
  this->synced_ = true;
  this->publish_state(this->destination_->state);
}

#ifdef USE_SENSOR
void AwoxMeshSwitch::publish_power_measurement(float power, float voltage) {
  if (this->power_sensor_ != nullptr)
    this->power_sensor_->publish_state(power);
  if (this->voltage_sensor_ != nullptr)
    this->voltage_sensor_->publish_state(voltage);
}
#endif

}  // namespace awox_mesh
}  // namespace esphome

#endif  // USE_SWITCH
#endif  // USE_ESP32
