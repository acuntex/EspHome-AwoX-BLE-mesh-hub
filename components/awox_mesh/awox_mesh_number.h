#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32
#ifdef USE_NUMBER

#include "esphome/components/number/number.h"

namespace esphome {
namespace awox_mesh {

class AwoxMesh;

// A duration of a lamp's color loop in milliseconds
class AwoxMeshDurationNumber : public number::Number {
 public:
  AwoxMeshDurationNumber(AwoxMesh *mesh, int dest, bool fade) : mesh_(mesh), dest_(dest), fade_(fade) {}

 protected:
  void control(float value) override;

  AwoxMesh *const mesh_;
  const int dest_;
  const bool fade_;
};

}  // namespace awox_mesh
}  // namespace esphome

#endif  // USE_NUMBER
#endif  // USE_ESP32
