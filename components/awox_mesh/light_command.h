// What a light entity asks of the mesh, and which changes of the entity are commands at all.
// No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#include <cstdint>

#include "mesh_intent.h"

namespace esphome {
namespace awox_mesh {

// Effect indexes of the entity, 1-based, in the order passed to add_effects()
static constexpr uint32_t EFFECT_NONE = 0;
static constexpr uint32_t EFFECT_COLOR_LOOP = 1;
static constexpr uint32_t EFFECT_CANDLE = 2;
// The color loop variants of one color family follow, preset 1 is effect EFFECT_CANDLE + 1
static constexpr uint32_t COLOR_LOOP_VARIANTS = 6;

// The effect that shows these flags of a device, `preset` is the variant last asked for
uint32_t effect_of(bool color_loop, bool candle, uint8_t preset);

static constexpr float MIN_MIREDS = 153.0f;
static constexpr float MAX_MIREDS = 370.0f;

// All conversions round-trip exactly (mesh -> float -> mesh)
float white_brightness_to_float(int value);
int float_to_white_brightness(float value);
float color_brightness_to_float(int value);
int float_to_color_brightness(float value);
float temperature_to_mireds(int value);
int mireds_to_temperature(float mireds);

enum class EntityColorMode : uint8_t { BRIGHTNESS, WHITE, RGB };

// The values of the light entity
struct EntityValues {
  bool on = false;
  EntityColorMode mode = EntityColorMode::BRIGHTNESS;
  uint8_t red = 0, green = 0, blue = 0;  // scaled so the brightest channel is 255
  uint8_t temperature = 0;               // mesh scale
  float brightness = 0;
  uint32_t effect = EFFECT_NONE;
};

// What is known of the device or group behind the entity
struct LightTarget {
  bool group = false;
  bool reported = false;  // a device that never reported: false
  bool color_mode = false;
  uint8_t red = 0, green = 0, blue = 0;
};

// `before` is what the entity had before the change
Command light_command(const EntityValues &now, const EntityValues &before, const LightTarget &target);

// Tells commands to the entity apart from the hub putting the entity to what the mesh shows
class ChangeGate {
 public:
  // For every change of the entity. `started` is false while the components are being set up.
  void changed(bool started) {
    if (this->publishing_) {
      // Only the change itself, what automations do with it afterwards is a command again
      this->publishing_ = false;
    } else if (started) {
      this->command_ = true;
    }
  }
  bool command_pending() const { return this->command_; }
  void command_taken() { this->command_ = false; }
  // The mesh must not publish to the entity: a command is not read yet, or we are inside a call to or from the mesh
  bool may_publish() const { return !this->command_ && !this->busy_; }
  void begin_publish() {
    this->busy_ = true;
    this->publishing_ = true;
  }
  void end_publish() {
    this->publishing_ = false;
    this->busy_ = false;
  }
  void begin_call() { this->busy_ = true; }
  void end_call() { this->busy_ = false; }

 protected:
  bool publishing_ = false;
  bool busy_ = false;
  bool command_ = false;
};

}  // namespace awox_mesh
}  // namespace esphome
