#include "disco.h"

#include <algorithm>

namespace esphome {
namespace awox_mesh {

static constexpr int MIN_RATE = 1, MAX_RATE = 20;
// Degrees of the color circle per change
static constexpr uint16_t HUE_STEP = 25;

void Disco::set_rate(int rate) { this->interval_ms_ = 1000 / std::clamp(rate, MIN_RATE, MAX_RATE); }

void Disco::set_auto_off(int minutes) { this->auto_off_ms_ = static_cast<uint32_t>(std::max(minutes, 0)) * 60000; }

void Disco::start(uint32_t now) {
  this->running_ = true;
  this->started_ = now;
  this->sent_at_ = now - this->interval_ms_;
  this->hue_ = 0;
}

bool Disco::expired(uint32_t now) const {
  return this->running_ && this->auto_off_ms_ > 0 && now - this->started_ >= this->auto_off_ms_;
}

bool Disco::next(uint32_t now, uint8_t &red, uint8_t &green, uint8_t &blue) {
  if (!this->running_ || now - this->sent_at_ < this->interval_ms_)
    return false;
  this->sent_at_ = now;
  // Full saturation and value: one channel full, one rising or falling, one dark
  const uint8_t rising = (this->hue_ % 60) * 255 / 60;
  const uint8_t falling = 255 - rising;
  const uint8_t table[6][3] = {{255, rising, 0}, {falling, 255, 0}, {0, 255, rising},
                               {0, falling, 255}, {rising, 0, 255}, {255, 0, falling}};
  const uint8_t *color = table[this->hue_ / 60];
  red = color[0];
  green = color[1];
  blue = color[2];
  this->hue_ = (this->hue_ + HUE_STEP) % 360;
  return true;
}

}  // namespace awox_mesh
}  // namespace esphome
