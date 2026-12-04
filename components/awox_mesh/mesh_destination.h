#pragma once

#include <cstdint>
#include <vector>
#include "esphome/core/hal.h"
#include "mesh_report.h"

namespace esphome {
namespace awox_mesh {

class Group;
class MeshEntity;

struct MeshDestinationState {
  unsigned char state[7];
};

class MeshDestination {
 public:
  bool state = false;
  bool color_mode = false;
  bool sequence_mode = false;
  bool candle_mode = false;
  unsigned char white_brightness = 0;
  unsigned char temperature = 0;
  unsigned char color_brightness = 0;
  unsigned char R = 0;
  unsigned char G = 0;
  unsigned char B = 0;

  bool online = false;
  // Set once an online report delivered a real state
  bool reported = false;
  // Product info received (devices) or device type known (groups)
  bool identified = false;
  // ESPHome entity configured for this device or group, nullptr when not in the YAML
  MeshEntity *entity = nullptr;

  // Set once a command was given for it, from then on the shown state is kept up to date
  bool commanded = false;
  // The last online report. For a device the fields above are this with the open wishes on top.
  ReportValues reported_values{};

  // A group keeps a commanded state until its members report the same, so members that have not reported yet do not
  // flip it back
  bool command_pending = false;
  uint32_t command_time = 0;

  void set_shown(const ReportValues &values) {
    this->state = values.state;
    this->color_mode = values.color_mode;
    this->sequence_mode = values.sequence_mode;
    this->candle_mode = values.candle_mode;
    this->white_brightness = values.white_brightness;
    this->temperature = values.temperature;
    this->color_brightness = values.color_brightness;
    this->R = values.red;
    this->G = values.green;
    this->B = values.blue;
  }

  ReportValues shown_values() const {
    ReportValues values;
    values.state = this->state;
    values.color_mode = this->color_mode;
    values.sequence_mode = this->sequence_mode;
    values.candle_mode = this->candle_mode;
    values.white_brightness = this->white_brightness;
    values.temperature = this->temperature;
    values.color_brightness = this->color_brightness;
    values.red = this->R;
    values.green = this->G;
    values.blue = this->B;
    return values;
  }

  virtual int dest() = 0;
  virtual const char *type() const = 0;
  virtual bool can_publish_state() = 0;
  virtual std::vector<Group *> get_groups() const = 0;
  virtual std::string state_as_string() = 0;

  const MeshDestinationState state_as_char() {
    MeshDestinationState state = {};

    state.state[0] = 0;
    if (this->state)
      state.state[0] += 1;
    if (this->color_mode)
      state.state[0] += 2;
    if (this->sequence_mode)
      state.state[0] += 4;
    if (this->candle_mode)
      state.state[0] += 8;
    if (this->online)
      state.state[0] += 16;

    state.state[1] = this->white_brightness;
    state.state[2] = this->temperature;
    state.state[3] = this->color_brightness;
    state.state[4] = this->R;
    state.state[5] = this->G;
    state.state[6] = this->B;

    return state;
  };
};

}  // namespace awox_mesh
}  // namespace esphome
