#include "esphome/core/defines.h"

#ifdef USE_ESP32
#ifdef USE_LIGHT

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>

#include "awox_mesh_light.h"
#include "awox_mesh.h"

#include "esphome/core/log.h"
#include "esphome/core/macros.h"

namespace esphome {
namespace awox_mesh {

static const char *const TAG = "awox.light";

bool AwoxMeshLight::has_color_() const { return this->device_type_ == DEVICE_TYPE_RGB; }

bool AwoxMeshLight::has_color_temperature_() const {
  return this->device_type_ == DEVICE_TYPE_RGB || this->device_type_ == DEVICE_TYPE_TW;
}

light::LightTraits AwoxMeshLight::get_traits() {
  auto traits = light::LightTraits();
  if (this->has_color_()) {
    traits.set_supported_color_modes({light::ColorMode::RGB, light::ColorMode::COLOR_TEMPERATURE});
  } else if (this->has_color_temperature_()) {
    traits.set_supported_color_modes({light::ColorMode::COLOR_TEMPERATURE});
  } else {
    traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
  }
  if (this->has_color_temperature_()) {
    traits.set_min_mireds(MIN_MIREDS);
    traits.set_max_mireds(MAX_MIREDS);
  }
  return traits;
}

void AwoxMeshLight::setup_state(light::LightState *state) {
  this->state_ = state;
  // Only defined with an RGB light, see __init__.py; without one there is no effect to add
#ifdef USE_LIGHT_EFFECTS
  if (this->has_color_()) {
    state->add_effects(this->effects_, std::size(this->effects_));
  }
#endif
}

std::unique_ptr<light::LightTransformer> AwoxMeshLight::create_default_transition() {
  return std::make_unique<AwoxMeshInstantTransition>();
}

EntityValues AwoxMeshLight::entity_values_(const light::LightColorValues &values, uint32_t effect) const {
  EntityValues entity;
  entity.on = values.is_on();
  if (values.get_color_mode() == light::ColorMode::RGB) {
    entity.mode = EntityColorMode::RGB;
  } else if (values.get_color_mode() == light::ColorMode::COLOR_TEMPERATURE) {
    entity.mode = EntityColorMode::WHITE;
  }
  entity.red = (uint8_t) std::lround(values.get_red() * 255.0f);
  entity.green = (uint8_t) std::lround(values.get_green() * 255.0f);
  entity.blue = (uint8_t) std::lround(values.get_blue() * 255.0f);
  entity.temperature = mireds_to_temperature(values.get_color_temperature());
  entity.brightness = values.get_brightness();
  entity.effect = effect;
  return entity;
}

LightTarget AwoxMeshLight::target_() const {
  LightTarget target;
  target.group = this->dest_ >= GROUP_DESTINATION;
  if (this->destination_ != nullptr) {
    target.reported = this->destination_->reported;
    target.color_mode = this->destination_->color_mode;
    target.red = this->destination_->R;
    target.green = this->destination_->G;
    target.blue = this->destination_->B;
  }
  return target;
}

// Called for every change of the entity, also when the values stay the same
void AwoxMeshLight::update_state(light::LightState *state) {
  this->gate_.changed(this->mesh_->started());
  if (!this->mesh_->started())
    this->baseline_ = this->entity_values_(state->current_values, state->get_current_effect_index());
}

// The whole of what is on is asked for, not only what changed: what the mesh really has may differ from what is shown
void AwoxMeshLight::write_state(light::LightState *state) {
  // Each step of a flash would be a mesh command, only send where it ends
  if (!this->gate_.command_pending() || state->is_transformer_active())
    return;
  this->gate_.command_taken();

  const EntityValues values = this->entity_values_(state->current_values, state->get_current_effect_index());
  const Command command = light_command(values, this->baseline_, this->target_());
  this->baseline_ = values;

  // The entity already shows what was asked for
  this->gate_.begin_call();
  this->mesh_->command(this->dest_, command);
  this->gate_.end_call();
  this->synced_ = true;
  if (this->destination_ != nullptr)
    this->last_published_ = this->destination_->state_as_char();
}

void AwoxMeshLight::publish_mesh_state() {
  MeshDestination *destination = this->destination_;
  // A command not yet read would be overwritten
  if (this->state_ == nullptr || destination == nullptr || !this->gate_.may_publish())
    return;

  const MeshDestinationState current = destination->state_as_char();
  if (this->synced_ && memcmp(current.state, this->last_published_.state, sizeof(current.state)) == 0)
    return;
  this->synced_ = true;
  this->last_published_ = current;

  auto call = this->state_->make_call();
  // The mesh reports its state after every boot, nothing is worth writing to flash
  call.set_save(false);
  call.set_state(destination->state);

  // Without a report only on and off are known, the entity keeps the rest
  if (!destination->reported) {
    this->publish_call_(call);
    return;
  }

  if (destination->color_mode && this->has_color_()) {
    call.set_color_mode(light::ColorMode::RGB);
    if (destination->R > 0 || destination->G > 0 || destination->B > 0)
      call.set_rgb(destination->R / 255.0f, destination->G / 255.0f, destination->B / 255.0f);
    call.set_brightness(color_brightness_to_float(destination->color_brightness));
  } else if (this->has_color_temperature_()) {
    call.set_color_mode(light::ColorMode::COLOR_TEMPERATURE);
    call.set_color_temperature(temperature_to_mireds(destination->temperature));
    call.set_brightness(white_brightness_to_float(destination->white_brightness));
  } else {
    call.set_brightness(white_brightness_to_float(destination->white_brightness));
  }

  if (this->has_color_()) {
    // The mesh does not say which color loop runs: keep the one the entity has
    const uint32_t current = this->state_->get_current_effect_index();
    const uint8_t preset = current > EFFECT_CANDLE ? current - EFFECT_CANDLE : 0;
    const uint32_t effect = effect_of(destination->sequence_mode, destination->candle_mode, preset);
    if (effect != this->state_->get_current_effect_index()) {
      call.set_effect(effect);
    }
  }

  this->publish_call_(call);
}

void AwoxMeshLight::publish_call_(light::LightCall &call) {
  this->gate_.begin_publish();
  // A default transition would run in the loop and look like a command
  const uint32_t transition = this->state_->get_default_transition_length();
  this->state_->set_default_transition_length(0);
  call.perform();
  this->state_->set_default_transition_length(transition);
  this->gate_.end_publish();
  // After a command given meanwhile, by an automation, the entity's values are that one's
  if (!this->gate_.command_pending())
    this->baseline_ = this->entity_values_(this->state_->remote_values, this->state_->get_current_effect_index());
}

}  // namespace awox_mesh
}  // namespace esphome

#endif  // USE_LIGHT
#endif  // USE_ESP32
