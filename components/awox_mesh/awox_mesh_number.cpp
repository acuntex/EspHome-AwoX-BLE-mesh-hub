#include "awox_mesh_number.h"

#ifdef USE_ESP32
#ifdef USE_NUMBER

#include "awox_mesh.h"

namespace esphome {
namespace awox_mesh {

void AwoxMeshDurationNumber::control(float value) {
  // Not sent: the value shown stays the one the device last told
  if (this->mesh_->set_duration(this->dest_, this->fade_, static_cast<uint32_t>(value)))
    this->publish_state(value);
}

}  // namespace awox_mesh
}  // namespace esphome

#endif  // USE_NUMBER
#endif  // USE_ESP32
