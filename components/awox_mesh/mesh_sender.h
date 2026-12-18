// The one place that decides which packet leaves next: wishes of all destinations and a small queue of requests.
// No ESPHome or ESP-IDF headers, so tests/unit can build it. Time as in mesh_intent.h.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>

#include "mesh_intent.h"

namespace esphome {
namespace awox_mesh {

static constexpr int BROADCAST_DESTINATION = 0xffff;
// Group addresses are the group id with this bit set
static constexpr int GROUP_DESTINATION = 0x8000;

// A packet before encryption
struct Packet {
  int dest = 0;
  uint8_t command = 0;
  std::string data;
};

enum class Request : uint8_t {
  STATUS,
  DEVICE_INFO,
  GROUPS,
  POWER_MEASUREMENT,
  // The argument is the group, bit 8 set to add
  SET_GROUP,
  // Saves what a device shows as a scene, or brings it back
  STORE_SCENE,
  LOAD_SCENE,
  // Settings of the color loop, sent before the effect starts
  FADE_DURATION,
  COLOR_DURATION,
  // Diagnostics
  COLOR_DURATION_QUERY,
  FADE_DURATION_QUERY,
  SCHEDULE_QUERY,  // the argument is a ScheduleSlot
  CLOCK_QUERY,
};

class MeshSender {
 public:
  explicit MeshSender(IntentSettings settings = {}) : settings_(settings) {}

  // Before the first destination is used
  void set_window(uint32_t window_ms) { this->settings_.window_ms = window_ms; }
  void set_retry_delay(uint32_t delay_ms) { this->settings_.retry_delay_ms = delay_ms; }

  // Where commands go to, reports come in and the shown state is read from. Created on first use.
  DestinationIntent &destination(int dest);

  // One waits per destination and kind, the newest argument counts. `argument` is for the durations.
  void request(int dest, Request kind, uint32_t argument = 0);

  // Sets a duration of the color loop and asks for it afterwards
  // False without a link: then it is only asked for
  bool set_duration(int dest, bool fade, uint32_t milliseconds);
  // Adds a device to one group or takes it out, then asks for its groups. False without a link.
  bool set_group(int dest, uint8_t group, bool member);
  // False without a link, a scene is not sent later
  bool set_scene(int dest, uint8_t scene, bool store);
  // Before a command is handed to destination(): a recall not sent yet is off, a scene to store goes first
  void command_given(int dest);
  // A command to only a part of `dest`: scenes waiting for it still count and go first
  void command_overlaps(int dest);
  // Whether diagnostic questions for the destination still wait to be sent
  bool has_requests(int dest) const;
  // Whether a group change of this device, or the question for its groups that follows one, still waits to be sent:
  // a group report that arrives now is from before the change
  bool group_change_on_its_way(int dest) const;

  // Whether any link can send. Call on changes.
  void set_link_up(bool up);

  // Ends wishes whose window is over. Call often.
  void tick(uint32_t now);

  // The next packet for a link that may send now, counted as sent. `can_take` says whether this link is the one for a
  // destination. False when there is nothing for it. Call tick() with the same time first, or a wish whose window is
  // over may still leave.
  bool take(uint32_t now, const std::function<bool(int)> &can_take, Packet &packet);

 protected:
  struct Pending {
    int dest;
    Request kind;
    uint32_t argument;
    bool before_wishes = false;
  };

  enum class Pass { FIRST_SEND, RESEND, ASK };

  bool take_wish_(Pass pass, uint32_t now, const std::function<bool(int)> &can_take, Packet &packet);
  void take_request_(std::deque<Pending>::iterator pending, uint32_t now, Packet &packet);
  void status_sent_(int dest, uint32_t now);

  IntentSettings settings_;
  std::map<int, DestinationIntent> destinations_;
  std::deque<Pending> requests_;
  // Destinations take turns, the next one is looked for after this one
  int last_served_ = -1;
  bool link_up_ = false;
  // After connecting, everything is asked once: what a remote did without a link was not seen
  bool ask_all_ = false;
};

}  // namespace awox_mesh
}  // namespace esphome
