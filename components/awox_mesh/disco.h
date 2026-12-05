// A rainbow sent to a mesh group. No ESPHome or ESP-IDF headers, so tests/unit can build it. Time as in mesh_intent.h.
#pragma once

#include <cstdint>

namespace esphome {
namespace awox_mesh {

class Disco {
 public:
  // Changes of color per second
  void set_rate(int rate);
  // Stops by itself after this many minutes, 0 never
  void set_auto_off(int minutes);
  void start(uint32_t now);
  void stop() { this->running_ = false; }
  bool running() const { return this->running_; }
  // True when the running time is over
  bool expired(uint32_t now) const;
  // The next color when it is time for one, and counts it as sent
  bool next(uint32_t now, uint8_t &red, uint8_t &green, uint8_t &blue);

 protected:
  bool running_ = false;
  uint32_t interval_ms_ = 200;
  uint32_t auto_off_ms_ = 0;
  uint32_t started_ = 0;
  uint32_t sent_at_ = 0;
  uint16_t hue_ = 0;  // degrees
};

}  // namespace awox_mesh
}  // namespace esphome
