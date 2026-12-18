// What one destination should show, what it last reported, and what to do about the difference.
// No ESPHome or ESP-IDF headers, so tests/unit can build it. Time is passed in: milliseconds, may wrap, and all calls
// must use the same clock.
#pragma once

#include <cstddef>
#include <cstdint>

#include "mesh_report.h"

namespace esphome {
namespace awox_mesh {

enum class Look : uint8_t { WHITE, COLOR, COLOR_LOOP, CANDLE };

struct LookValue {
  Look kind = Look::WHITE;
  uint8_t temperature = 0;                    // WHITE
  uint8_t red = 0, green = 0, blue = 0;       // COLOR
  // COLOR_LOOP: 0 all colors, 1 red, 2 yellow, 3 green, 4 cyan, 5 blue, 6 magenta. Reports do not say it.
  uint8_t preset = 0;
};

struct IntentValues {
  bool power = false;
  LookValue look{};
  uint8_t brightness = 0;  // of the white or color look, meaningless in an effect
};

// The fields a command sets
struct Command {
  bool has_power = false;
  bool power = false;
  bool has_look = false;
  LookValue look{};
  bool has_brightness = false;
  uint8_t brightness = 0;
  // Which look the brightness is meant for, when no look is given and the destination's may not be known
  bool has_brightness_look = false;
  Look brightness_look = Look::WHITE;
};

enum class Action { NONE, SEND_POWER, SEND_LOOK, SEND_BRIGHTNESS, REQUEST_STATUS };

struct IntentSettings {
  uint32_t window_ms = 5000;
  uint32_t retry_delay_ms = 3000;
  // Send each wish once and forget it, for a destination that never reports (a group)
  bool once = false;
};

class DestinationIntent {
 public:
  explicit DestinationIntent(IntentSettings settings = {}) : settings_(settings) {}

  // A command from Home Assistant. The newest one wins.
  void command(const Command &command, uint32_t now);

  // Like command(), for putting a destination back after the hub itself sent it colors it does not track: until the
  // packets have left and their reports had time, other values are not taken for someone else's doing
  void restore(const Command &command, uint32_t now);

  // A report of the destination marked online. Offline reports must not be passed in.
  // True when it shows that someone else acted and open wishes were dropped for that.
  bool report(const ReportValues &values, uint32_t now);

  // Give up all wishes
  void drop() { this->drop_all_(); }

  // No link to the mesh any more: what a remote does from here on is not seen.
  void link_lost();

  // Ends wishes whose window is over. Call often; `link_up` says whether packets can be sent.
  void tick(uint32_t now, bool link_up);

  // The next packet to send, and what to call once it left
  Action next(uint32_t now) const;
  void sent(Action action, uint32_t now);
  // True for a SEND_ action whose value has not left yet
  bool first_send(Action action) const;
  // True while unsent wishes wait for the answer that tells whether they are still wanted
  bool asks_before_sending() const;

  // The reported values overlaid with the open wishes
  IntentValues shown() const;
  // The same on top of a report's fields, which keep white and color brightness apart
  ReportValues overlay(const ReportValues &reported) const;
  bool has_report() const { return this->has_report_; }
  bool has_open_wishes() const;
  // Which of the two brightness values a SEND_BRIGHTNESS is for
  bool brightness_is_color() const;

 protected:
  enum Field { POWER, LOOK, BRIGHTNESS, FIELDS };
  // Enough for a slider moved during a whole window at one packet per 180 ms
  static constexpr size_t IN_FLIGHT = 32;

  struct Wish {
    bool open = false;
    bool sent = false;
    bool query = false;    // a report showed the old value, ask before deciding
    bool queried = false;  // asked, the next report that still shows the old value ends it
    bool doubted = false;  // a report showed no change: send nothing any more, only ask
    uint32_t value = 0;
    uint32_t since = 0;
    uint32_t sent_at = 0;
    uint32_t queried_at = 0;
  };

  // Values of a field that left the hub and were not reported yet, oldest first. A report may show one of them;
  // once it did, neither it nor an older one is expected again.
  struct InFlight {
    uint32_t values[IN_FLIGHT] = {};
    // The number of the packet a value left with, see packet_
    uint16_t packets[IN_FLIGHT] = {};
    size_t count = 0;
    void add(uint32_t value, uint16_t packet);
    // False when `value` is not on its way, else `packet` is the one it left with
    bool arrived(uint32_t value, uint16_t &packet);
    // What left before `packet` is not expected any more
    void overtaken(uint16_t packet);
    bool has(uint32_t value) const;
  };

  void set_(Field field, uint32_t value, uint32_t now);
  void drop_all_();
  void forget_if_idle_();
  bool someone_else_(const uint32_t *values) const;
  bool blocked_() const;
  bool covered_by_other_packet_(Field field) const;
  bool wants_effect_() const;
  // A brightness that left for an effect: nothing confirms it for sure, so it is only shown until a report comes
  bool shown_only_(Field field) const;

  IntentSettings settings_;
  // The look the brightness wish belongs to, white and color have their own value
  uint32_t brightness_kind_ = 0;
  uint8_t preset_ = 0;  // of the color loop last asked for
  // Which brightness the command named, an effect does not tell
  bool has_brightness_hint_ = false;
  bool brightness_hint_color_ = false;
  Wish wishes_[FIELDS];
  InFlight in_flight_[FIELDS];
  // Counts the packets sent, may wrap: far more than IN_FLIGHT apart is never compared
  uint16_t packet_ = 0;
  uint32_t reported_[FIELDS] = {};
  bool has_report_ = false;
  // The color mode of the last report, an effect does not say it by its look
  bool reported_color_mode_ = false;
  // Set after a link gap: nothing is sent before a report shows the current state
  bool stale_ = false;
  bool stale_asked_ = false;
  uint32_t stale_asked_at_ = 0;
  // The window of a wish ran out: ask once what is true now
  bool final_query_ = false;
  // A wish ran out while others were still open
  bool lapsed_ = false;
  uint32_t last_tick_ = 0;
  // Packets whose report is still to come: a destination reports after each one, also when nothing changed
  // (measured 0.18 s). Right after a packet a report may be the late one of the packet before.
  static constexpr uint32_t LATE_REPORT_MS = 600;
  uint8_t unreported_ = 0;
  uint32_t last_packet_ = 0;
  // See restore()
  static constexpr uint32_t LEFT_OVER_MS = 1000;
  // Colors of a show come late: copies were seen about 3 s after the last packet
  static constexpr uint32_t LATE_COLOR_MS = 5000;
  bool late_color_seen_ = false;
  uint32_t restored_look_ = UINT32_MAX;
  bool restoring_ = false;
};

}  // namespace awox_mesh
}  // namespace esphome
