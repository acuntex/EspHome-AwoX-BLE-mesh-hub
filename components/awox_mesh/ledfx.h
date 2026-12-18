// Colors received by DDP (as LedFx sends them) for a list of mesh destinations. No ESPHome or ESP-IDF headers, so
// tests/unit can build it. Time as in mesh_intent.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "mesh_report.h"

namespace esphome {
namespace awox_mesh {

// "g201, g202, 20051": group 201, group 202, device 20051. Empty when anything is not understood.
std::vector<int> parse_layout(const std::string &text);

// Whether a command to `dest` (with these members, if it is a group) switches an armed receiver off
bool command_disarms(bool armed, int dest, const std::vector<int> &dest_members, const std::vector<int> &layout,
                     const std::vector<int> &devices);
// The devices behind a layout. False when it is empty or a group has no known device: that one could not be restored.
bool layout_members(const std::vector<int> &layout, const std::function<std::vector<int>(int)> &members_of_group,
                    std::vector<int> &devices);

// While an armed receiver gets frames, captured states are not restored: after a lost link it takes over again
inline bool keep_snapshot(bool armed, bool streaming) { return armed && streaming; }
// Whether the state of a device is captured already
bool has_snapshot(const std::vector<std::pair<int, ReportValues>> &before, int mesh_id);

// Whether a report of a device is the moment to capture it for the running show: a member that has no state kept yet
inline bool joins_show(bool show_running, bool member, bool has_snapshot) {
  return show_running && member && !has_snapshot;
}

// What a show gives back to a device it could not capture when it started, taken from the first report after that.
// A plain color can already be one of the show: then the look it was last known to have, with the power of the report
// (someone may just have switched it on at the wall). Anything else is its own state, a show only sends plain colors.
// A device never heard of gives the report itself, nothing better is known.
ReportValues joined_snapshot(bool known, const ReportValues &last_known, const ReportValues &report);

// A restore its device has not confirmed yet
struct PendingRestore {
  int mesh_id;
  ReportValues before;
  // How often it was given again
  uint8_t tries = 0;
  // The color the show left on the device, as far as it was heard
  bool has_left = false;
  ReportValues left{};
};
// Reports of a device that is hard to reach still arrive through the mesh, so a restore can run out again
constexpr uint8_t RESTORE_TRIES = 3;
// What the device last reported, when the restore is given and in the moment after the show in which its last colors
// still come in: a lit plain color is what the show left on it
void seen_before_restoring(PendingRestore &pending, bool known, const ReportValues &report);
enum class Pending { KEEP, AGAIN, DONE };
// What becomes of such a restore at a report of its device. `open` while packets of it may still leave: until then
// the sender decides, and tells when someone else acted. After that the device was out of reach, switched off at the
// wall, or did not take it. AGAIN only when it is lit in exactly the color the show left and that is not its own:
// then nobody touched it since. Anything else it shows is someone's choice, by remote or app.
Pending pending_restore(const PendingRestore &pending, bool open, bool someone_else, const ReportValues &report);

// Removes the states of devices that are not among `members` from the list and returns them
std::vector<std::pair<int, ReportValues>> take_outside(std::vector<std::pair<int, ReportValues>> &before,
                                                       const std::vector<int> &members);

class LedReceiver {
 public:
  // Pixel i goes to destination i
  void set_layout(const std::vector<int> &destinations);
  // Packets per second for all destinations together
  void set_rate(int per_second);
  // A packet from the network, true when it is a color frame
  bool frame(const uint8_t *packet, size_t size, uint32_t now);
  // Forgets the colors received and sent
  void reset();
  // Everything received is to be sent again
  void resend();
  // True while frames arrive
  bool streaming(uint32_t now);
  // The next destination whose color changed, when it is time for a packet, and counts it as sent
  bool next(uint32_t now, int &destination, uint8_t &red, uint8_t &green, uint8_t &blue);
  const std::vector<int> &destinations() const { return this->destinations_; }

 protected:
  struct Pixel {
    uint32_t wanted = NONE;
    uint32_t sent = NONE;
  };
  static constexpr uint32_t NONE = 0xFFFFFFFF;

  std::vector<int> destinations_;
  std::vector<Pixel> pixels_;
  uint32_t interval_ms_ = 200;
  uint32_t frame_at_ = 0;
  uint32_t sent_at_ = 0;
  bool received_ = false;
  bool sent_ = false;
  size_t cursor_ = 0;
};

}  // namespace awox_mesh
}  // namespace esphome
