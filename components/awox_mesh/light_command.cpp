#include "light_command.h"

#include <algorithm>
#include <cmath>

namespace esphome {
namespace awox_mesh {

static constexpr int MAX_TEMPERATURE = 0x7f;
static constexpr int MIN_WHITE_BRIGHTNESS = 1;
static constexpr int MAX_WHITE_BRIGHTNESS = 0x7f;
static constexpr int MIN_COLOR_BRIGHTNESS = 0x0a;
static constexpr int MAX_COLOR_BRIGHTNESS = 0x64;
static constexpr int COLOR_BRIGHTNESS_STEPS = MAX_COLOR_BRIGHTNESS - MIN_COLOR_BRIGHTNESS + 1;

float white_brightness_to_float(int value) {
  return (float) std::max(value, MIN_WHITE_BRIGHTNESS) / (float) MAX_WHITE_BRIGHTNESS;
}

int float_to_white_brightness(float value) {
  return std::clamp((int) std::lround(value * MAX_WHITE_BRIGHTNESS), MIN_WHITE_BRIGHTNESS, MAX_WHITE_BRIGHTNESS);
}

float color_brightness_to_float(int value) {
  return (float) (std::max(value, MIN_COLOR_BRIGHTNESS) - MIN_COLOR_BRIGHTNESS + 1) / (float) COLOR_BRIGHTNESS_STEPS;
}

int float_to_color_brightness(float value) {
  return std::clamp((int) std::lround(value * COLOR_BRIGHTNESS_STEPS) - 1 + MIN_COLOR_BRIGHTNESS, MIN_COLOR_BRIGHTNESS,
                    MAX_COLOR_BRIGHTNESS);
}

float temperature_to_mireds(int value) {
  return MIN_MIREDS + (float) value * (MAX_MIREDS - MIN_MIREDS) / (float) MAX_TEMPERATURE;
}

int mireds_to_temperature(float mireds) {
  return std::clamp((int) std::lround((mireds - MIN_MIREDS) * MAX_TEMPERATURE / (MAX_MIREDS - MIN_MIREDS)), 0,
                    MAX_TEMPERATURE);
}

// ESPHome scales colors so the brightest channel is 255, compare the mesh color the same way
static bool same_color(const LightTarget &target, int red, int green, int blue) {
  const int max = std::max({(int) target.red, (int) target.green, (int) target.blue});
  if (max == 0)
    return false;
  return std::lround(target.red * 255.0f / max) == red && std::lround(target.green * 255.0f / max) == green &&
         std::lround(target.blue * 255.0f / max) == blue;
}

// The look the entity's values stand for, none for a light that only dims
static bool look_of(const EntityValues &values, LookValue &look) {
  look = LookValue{};
  if (values.effect != EFFECT_NONE) {
    look.kind = values.effect == EFFECT_CANDLE ? Look::CANDLE : Look::COLOR_LOOP;
    look.preset = values.effect > EFFECT_CANDLE ? values.effect - EFFECT_CANDLE : 0;
  } else if (values.mode == EntityColorMode::RGB) {
    look.kind = Look::COLOR;
    look.red = values.red;
    look.green = values.green;
    look.blue = values.blue;
  } else if (values.mode == EntityColorMode::WHITE) {
    look.temperature = values.temperature;
  } else {
    return false;
  }
  return true;
}

static bool same_look(const EntityValues &a, const EntityValues &b) {
  LookValue first, second;
  const bool has_first = look_of(a, first);
  const bool has_second = look_of(b, second);
  return has_first == has_second && first.kind == second.kind && first.temperature == second.temperature &&
         first.red == second.red && first.green == second.green && first.blue == second.blue &&
         first.preset == second.preset;
}

uint32_t effect_of(bool color_loop, bool candle, uint8_t preset) {
  if (color_loop)
    return preset >= 1 && preset <= COLOR_LOOP_VARIANTS ? EFFECT_CANDLE + preset : EFFECT_COLOR_LOOP;
  return candle ? EFFECT_CANDLE : EFFECT_NONE;
}

Command light_command(const EntityValues &now, const EntityValues &before, const LightTarget &target) {
  Command command;
  command.has_power = true;
  command.power = now.on;
  if (!now.on)
    return command;

  // A group has no state of its own and an unreported device an unknown one: ask only for what was changed, the
  // entity's other values would overwrite what is there
  const bool unknown = target.group || !target.reported;
  const bool effect = now.effect != EFFECT_NONE;
  const bool same_effect = effect && now.effect == before.effect;
  // The entity's own number: the two mesh scales differ, so converted ones are not comparable
  const bool same_brightness = std::fabs(now.brightness - before.brightness) < 0.002f;
  // The mesh keeps one brightness for color and one for white, under an effect the one of its color mode
  const bool color_brightness = effect ? target.color_mode : now.mode == EntityColorMode::RGB;

  // A running effect is not started again
  command.has_look = look_of(now, command.look) && !same_effect && !(unknown && same_look(now, before));
  // Keep the mesh's own numbers for the color it already has
  if (command.has_look && command.look.kind == Look::COLOR && target.color_mode &&
      same_color(target, now.red, now.green, now.blue)) {
    command.look.red = target.red;
    command.look.green = target.green;
    command.look.blue = target.blue;
  }

  // Under an effect nothing confirms a brightness, so only a changed one is sent
  command.has_brightness = !(same_brightness && (unknown || effect));
  command.brightness = color_brightness ? float_to_color_brightness(now.brightness)
                                        : float_to_white_brightness(now.brightness);
  // Say which brightness is meant where the look does not tell: an effect has none of its own, and without a look the
  // destination's may not be known
  if (command.has_brightness && (effect || !command.has_look)) {
    command.has_brightness_look = true;
    command.brightness_look = color_brightness ? Look::COLOR : Look::WHITE;
  }
  return command;
}

}  // namespace awox_mesh
}  // namespace esphome
