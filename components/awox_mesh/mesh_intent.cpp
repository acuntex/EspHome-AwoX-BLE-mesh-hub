#include "mesh_intent.h"

namespace esphome {
namespace awox_mesh {

// Every field is compared as one number
static uint32_t encode_look(const LookValue &look) {
  const uint32_t kind = static_cast<uint32_t>(look.kind) << 24;
  if (look.kind == Look::WHITE)
    return kind | look.temperature;
  if (look.kind == Look::COLOR)
    return kind | (look.red << 16) | (look.green << 8) | look.blue;
  if (look.kind == Look::COLOR_LOOP)
    return kind | look.preset;
  return kind;
}

static LookValue decode_look(uint32_t value) {
  LookValue look;
  look.kind = static_cast<Look>(value >> 24);
  if (look.kind == Look::WHITE) {
    look.temperature = value & 0xff;
  } else if (look.kind == Look::COLOR) {
    look.red = (value >> 16) & 0xff;
    look.green = (value >> 8) & 0xff;
    look.blue = value & 0xff;
  } else if (look.kind == Look::COLOR_LOOP) {
    look.preset = value & 0xff;
  }
  return look;
}

static bool is_effect(uint32_t look) {
  const Look kind = static_cast<Look>(look >> 24);
  return kind == Look::COLOR_LOOP || kind == Look::CANDLE;
}

static LookValue look_of(const ReportValues &values) {
  LookValue look;
  if (values.sequence_mode) {
    look.kind = Look::COLOR_LOOP;
  } else if (values.candle_mode) {
    look.kind = Look::CANDLE;
  } else if (values.color_mode) {
    look.kind = Look::COLOR;
    look.red = values.red;
    look.green = values.green;
    look.blue = values.blue;
  } else {
    look.temperature = values.temperature;
  }
  return look;
}

void DestinationIntent::InFlight::add(uint32_t value, uint16_t packet) {
  if (this->count == IN_FLIGHT) {
    for (size_t i = 1; i < IN_FLIGHT; i++) {
      this->values[i - 1] = this->values[i];
      this->packets[i - 1] = this->packets[i];
    }
    this->count--;
  }
  this->values[this->count] = value;
  this->packets[this->count++] = packet;
}

bool DestinationIntent::InFlight::has(uint32_t value) const {
  for (size_t i = 0; i < this->count; i++) {
    if (this->values[i] == value)
      return true;
  }
  return false;
}

bool DestinationIntent::InFlight::arrived(uint32_t value, uint16_t &packet) {
  for (size_t i = 0; i < this->count; i++) {
    if (this->values[i] != value)
      continue;
    packet = this->packets[i];
    const size_t rest = this->count - i - 1;
    for (size_t j = 0; j < rest; j++) {
      this->values[j] = this->values[i + 1 + j];
      this->packets[j] = this->packets[i + 1 + j];
    }
    this->count = rest;
    return true;
  }
  return false;
}

void DestinationIntent::InFlight::overtaken(uint16_t packet) {
  size_t kept = 0;
  for (size_t i = 0; i < this->count; i++) {
    if (static_cast<int16_t>(this->packets[i] - packet) < 0)
      continue;
    this->values[kept] = this->values[i];
    this->packets[kept++] = this->packets[i];
  }
  this->count = kept;
}

bool DestinationIntent::has_open_wishes() const {
  for (const Wish &wish : this->wishes_) {
    if (wish.open)
      return true;
  }
  return false;
}

void DestinationIntent::set_(Field field, uint32_t value, uint32_t now) {
  Wish &wish = this->wishes_[field];
  wish = Wish{};
  wish.open = true;
  wish.value = value;
  wish.since = now;
}

void DestinationIntent::command(const Command &command, uint32_t now) {
  this->final_query_ = false;
  this->lapsed_ = false;
  this->restoring_ = false;
  // A question that went unanswered long ago is asked again, and the window waits until it left
  if (this->stale_asked_ && now - this->stale_asked_at_ >= this->settings_.retry_delay_ms)
    this->stale_asked_ = false;
  // What the destination ignored is given up, it must not hold back this command
  bool look_given_up = false;
  for (Wish &wish : this->wishes_) {
    if (wish.open && wish.doubted) {
      wish.open = false;
      look_given_up = look_given_up || &wish == &this->wishes_[LOOK];
    }
  }
  if (look_given_up)
    this->wishes_[BRIGHTNESS].open = false;
  if (command.has_power && !command.power) {
    this->wishes_[LOOK].open = false;
    this->wishes_[BRIGHTNESS].open = false;
    this->set_(POWER, 0, now);
    return;
  }
  if (command.has_look) {
    // White and color have separate brightness values, a wish for the one does not apply to the other
    if (!command.has_brightness && decode_look(encode_look(this->shown().look)).kind != command.look.kind)
      this->wishes_[BRIGHTNESS].open = false;
    this->set_(LOOK, encode_look(command.look), now);
  }
  if (command.has_brightness) {
    Look kind = command.has_look ? command.look.kind : this->shown().look.kind;
    if (!command.has_look && command.has_brightness_look && kind != Look::COLOR_LOOP && kind != Look::CANDLE)
      kind = command.brightness_look;
    this->brightness_kind_ = static_cast<uint32_t>(kind);
    this->has_brightness_hint_ = command.has_brightness_look;
    this->brightness_hint_color_ = command.brightness_look == Look::COLOR;
    this->set_(BRIGHTNESS, command.brightness, now);
  }
  if (command.has_power)
    this->set_(POWER, 1, now);
}

void DestinationIntent::restore(const Command &command, uint32_t now) {
  this->command(command, now);
  this->restoring_ = true;
  this->late_color_seen_ = false;
  this->restored_look_ = command.has_look ? encode_look(command.look) : UINT32_MAX;
}

void DestinationIntent::forget_if_idle_() {
  if (this->has_open_wishes())
    return;
  for (InFlight &in_flight : this->in_flight_)
    in_flight.count = 0;
  this->stale_asked_ = false;
  this->unreported_ = 0;
  if (this->lapsed_) {
    this->lapsed_ = false;
    this->final_query_ = true;
  }
}

void DestinationIntent::drop_all_() {
  for (Wish &wish : this->wishes_)
    wish.open = false;
  this->final_query_ = false;
  this->lapsed_ = false;
  this->forget_if_idle_();
}

// A field may only change to something the hub sent and has not seen yet
bool DestinationIntent::someone_else_(const uint32_t *values) const {
  if (!this->has_report_)
    return false;
  // No report can confirm the brightness of an effect
  const bool effect = is_effect(values[LOOK]) || this->wants_effect_();
  // Only another kind of look has its own brightness, a new temperature or color keeps it
  const bool look_arrives =
      (values[LOOK] >> 24) != (this->reported_[LOOK] >> 24) && this->in_flight_[LOOK].has(values[LOOK]);
  // A brightness packet switches to its kind of look by itself, showing the color or temperature stored there
  // and its own brightness: without that it is a remote that chose this kind of look
  const bool dim_switches = this->in_flight_[BRIGHTNESS].has(values[BRIGHTNESS]) &&
                            (values[LOOK] >> 24) == this->brightness_kind_ &&
                            (values[LOOK] >> 24) != (this->reported_[LOOK] >> 24);
  for (int f = 0; f < FIELDS; f++) {
    if (values[f] == this->reported_[f] || this->in_flight_[f].has(values[f]))
      continue;
    if (dim_switches && f != POWER)
      continue;
    // The two brightness values are linked, a new look brings its own
    if (f == BRIGHTNESS && (effect || look_arrives))
      continue;
    return true;
  }
  return false;
}

bool DestinationIntent::report(const ReportValues &report, uint32_t now) {
  uint32_t values[FIELDS];
  values[POWER] = report.state ? 1 : 0;
  LookValue reported_look = look_of(report);
  // A report does not say which color loop runs: it is the one last asked for
  reported_look.preset = reported_look.kind == Look::COLOR_LOOP ? this->preset_ : 0;
  values[LOOK] = encode_look(reported_look);
  values[BRIGHTNESS] = report.color_mode ? report.color_brightness : report.white_brightness;

  // This report answers one packet. After long enough no other report is coming any more.
  if (now - this->last_packet_ >= this->settings_.retry_delay_ms) {
    this->unreported_ = 0;
  } else if (this->unreported_ > 0) {
    this->unreported_--;
  }

  // While restoring, a value that is not the wanted one may still be one of the colors the destination was sent
  if (this->restoring_) {
    bool unsent = false;
    for (const Wish &wish : this->wishes_)
      unsent = unsent || (wish.open && !wish.sent);
    bool wanted = true;
    for (int f = 0; f < FIELDS; f++)
      wanted = wanted && (!this->wishes_[f].open || this->wishes_[f].value == values[f]);
    if (!wanted && (unsent || now - this->last_packet_ < LEFT_OVER_MS)) {
      for (int f = 0; f < FIELDS; f++)
        this->reported_[f] = values[f];
      this->reported_color_mode_ = report.color_mode;
      this->has_report_ = true;
      this->stale_ = false;
      this->stale_asked_ = false;
      return false;
    }
    // A color report later than that can be a late copy of a show color, or a remote. Ask before sending anything;
    // what is reported once the question has left is judged as usual. A switched off lamp is never a late copy.
    const bool own_look = values[LOOK] == this->restored_look_;
    const bool asked = this->late_color_seen_ && (!this->stale_ || this->stale_asked_);
    if (!wanted && !own_look && !asked && report.state && reported_look.kind == Look::COLOR &&
        now - this->last_packet_ < LATE_COLOR_MS) {
      this->late_color_seen_ = true;
      this->stale_ = true;
      this->stale_asked_ = false;
      return false;
    }
    // The restore's own color with something still missing: late colors may follow
    if (wanted || !own_look)
      this->restoring_ = unsent;
  }

  this->final_query_ = false;
  const bool open = this->has_open_wishes();
  const bool someone_else = open && this->someone_else_(values);
  if (someone_else) {
    this->drop_all_();
  } else if (open) {
    const bool after_gap = this->stale_;
    const bool effect = is_effect(values[LOOK]) || this->wants_effect_();
    bool given_up = false;
    // No change at all, not even one an earlier packet of the hub explains
    bool unchanged = this->has_report_;
    for (int f = 0; f < FIELDS; f++)
      unchanged = unchanged && values[f] == this->reported_[f];
    // Soon after the last packet and with more reports due, this one says nothing about the last packet
    unchanged = unchanged && (this->unreported_ == 0 || now - this->last_packet_ >= LATE_REPORT_MS);
    for (int f = 0; f < FIELDS; f++) {
      Wish &wish = this->wishes_[f];
      // A field that did not change says nothing about what is still on its way
      uint16_t packet;
      if ((!this->has_report_ || values[f] != this->reported_[f]) && this->in_flight_[f].arrived(values[f], packet)) {
        // The packet that brought it got there, so one that left before it is lost and not late: a value of such a
        // packet showing up from here on is someone else's
        for (InFlight &in_flight : this->in_flight_)
          in_flight.overtaken(packet);
      }
      if (!wish.open || (f == BRIGHTNESS && (effect || (values[LOOK] >> 24) != this->brightness_kind_)))
        continue;
      // A report says nothing about a packet that has not left, except that it is not needed after a gap
      if (!wish.sent) {
        if (after_gap && values[f] == wish.value)
          wish.open = false;
        continue;
      }
      if (values[f] == wish.value) {
        wish.open = false;
      } else if (after_gap && f == LOOK) {
        wish.sent = false;  // lost in the gap, and it has to go before its brightness
      } else if (!unchanged || after_gap) {
        // On its way: this is an earlier value of the hub's own, or the first answer after a gap
      } else if (!wish.doubted) {
        wish.doubted = true;
        wish.query = true;
        wish.queried = false;
      } else if (wish.queried && static_cast<int32_t>(now - wish.queried_at) > 0) {
        given_up = true;  // still nothing after asking: the packet was lost, or someone undid it
      }
    }
    // An effect that is there takes no brightness any more, a packet that left was its only try
    const Wish &dim = this->wishes_[BRIGHTNESS];
    if (is_effect(values[LOOK]) && !this->wishes_[LOOK].open && dim.open && dim.sent)
      this->wishes_[BRIGHTNESS].open = false;
    if (given_up)
      this->drop_all_();
    this->forget_if_idle_();
  }
  this->stale_ = false;
  this->stale_asked_ = false;

  for (int f = 0; f < FIELDS; f++)
    this->reported_[f] = values[f];
  this->reported_color_mode_ = report.color_mode;
  this->has_report_ = true;
  return someone_else;
}

void DestinationIntent::link_lost() {
  if (this->settings_.once)
    return;
  this->stale_ = true;
  this->stale_asked_ = false;
}

void DestinationIntent::tick(uint32_t now, bool link_up) {
  const uint32_t elapsed = now - this->last_tick_;
  this->last_tick_ = now;
  // Before anything expires: a blocked destination stays blocked for all its wishes
  const bool blocked = this->blocked_();
  bool expired = false;
  bool doubted_expired = false;
  bool look_expired = false;
  for (Wish &wish : this->wishes_) {
    if (!wish.open)
      continue;
    // Waiting for its turn does not use up the window, waiting for a link or a report does
    if (link_up && !wish.sent && !blocked && (!this->stale_ || !this->stale_asked_)) {
      const uint32_t age = now - wish.since;
      wish.since += elapsed < age ? elapsed : age;
    }
    if (now - wish.since >= this->settings_.window_ms) {
      wish.open = false;
      expired = true;
      doubted_expired = doubted_expired || wish.doubted;
      look_expired = look_expired || &wish == &this->wishes_[LOOK];
    }
  }
  if (!expired)
    return;
  // A brightness whose look never got there must not go to the look that is still on
  Wish &dim = this->wishes_[BRIGHTNESS];
  if (look_expired && dim.open && !dim.sent && (this->reported_[LOOK] >> 24) != this->brightness_kind_)
    dim.open = false;
  // What was held back behind a doubted wish must not leave after all
  if (doubted_expired) {
    for (Wish &wish : this->wishes_)
      wish.open = false;
  }
  this->lapsed_ = !this->settings_.once;
  this->forget_if_idle_();
}

// Once a report showed no change nothing is sent any more, only asked
bool DestinationIntent::blocked_() const {
  for (const Wish &wish : this->wishes_) {
    if (wish.open && wish.doubted)
      return true;
  }
  return false;
}

bool DestinationIntent::wants_effect_() const {
  return this->wishes_[LOOK].open && is_effect(this->wishes_[LOOK].value);
}

bool DestinationIntent::shown_only_(Field field) const {
  if (field != BRIGHTNESS || !this->wishes_[BRIGHTNESS].sent)
    return false;
  return this->wants_effect_() ||
         (this->has_report_ && is_effect(this->reported_[LOOK]) && !this->wishes_[LOOK].open);
}

// A color, temperature or brightness packet switches on by itself
bool DestinationIntent::covered_by_other_packet_(Field field) const {
  return field == POWER && this->wishes_[POWER].value == 1 &&
         (this->wishes_[LOOK].open || this->wishes_[BRIGHTNESS].open);
}

Action DestinationIntent::next(uint32_t now) const {
  static const Action SEND[FIELDS] = {Action::SEND_POWER, Action::SEND_LOOK, Action::SEND_BRIGHTNESS};

  if (!this->has_open_wishes())
    return this->final_query_ ? Action::REQUEST_STATUS : Action::NONE;
  if (this->stale_) {
    const bool wait = this->stale_asked_ && now - this->stale_asked_at_ < this->settings_.retry_delay_ms;
    return wait ? Action::NONE : Action::REQUEST_STATUS;
  }
  if (this->blocked_()) {
    for (const Wish &wish : this->wishes_) {
      if (!wish.open || !wish.doubted)
        continue;
      if (wish.query || now - wish.queried_at >= this->settings_.retry_delay_ms)
        return Action::REQUEST_STATUS;
    }
    return Action::NONE;
  }
  for (int f = 0; f < FIELDS; f++) {
    if (this->wishes_[f].open && !this->wishes_[f].sent && !this->covered_by_other_packet_(static_cast<Field>(f)))
      return SEND[f];
  }
  // Ask about a value that may already be there only while nothing else is waiting to show up: the answer to such a
  // question, unchanged, would look as if the other packet had been ignored
  bool ask = false;
  bool differs = false;
  Action resend = Action::NONE;
  for (int f = 0; f < FIELDS; f++) {
    const Wish &wish = this->wishes_[f];
    if (!wish.open || !wish.sent || this->covered_by_other_packet_(static_cast<Field>(f)) ||
        this->shown_only_(static_cast<Field>(f)))
      continue;
    const bool there = this->has_report_ && this->reported_[f] == wish.value;
    differs = differs || !there;
    const bool asked_later = wish.queried && static_cast<int32_t>(wish.queried_at - wish.sent_at) >= 0;
    if (now - (asked_later ? wish.queried_at : wish.sent_at) < this->settings_.retry_delay_ms)
      continue;
    // The value is there but no report followed the packet: it or its report was lost, ask instead of sending again
    if (there && !asked_later) {
      ask = true;
    } else if (resend == Action::NONE) {
      resend = SEND[f];
    }
  }
  // Switching on that nothing has shown yet: the other wishes may all be there already, then only power is missing
  const Wish &power = this->wishes_[POWER];
  if (resend == Action::NONE && power.open && power.sent && this->covered_by_other_packet_(POWER) &&
      this->has_report_ && this->reported_[POWER] != power.value) {
    differs = true;
    if (now - power.sent_at >= this->settings_.retry_delay_ms)
      resend = Action::SEND_POWER;
  }
  if (resend != Action::NONE)
    return resend;
  return ask && !differs ? Action::REQUEST_STATUS : Action::NONE;
}

void DestinationIntent::sent(Action action, uint32_t now) {
  if (action == Action::NONE)
    return;
  if (action == Action::REQUEST_STATUS) {
    this->final_query_ = false;
    if (this->stale_) {
      this->stale_asked_ = true;
      this->stale_asked_at_ = now;
      return;
    }
    for (int f = 0; f < FIELDS; f++) {
      Wish &wish = this->wishes_[f];
      const bool silent = this->has_report_ && this->reported_[f] == wish.value;
      if (wish.open && wish.sent && (wish.query || wish.doubted || silent)) {
        wish.query = false;
        wish.queried = true;
        wish.queried_at = now;
      }
    }
    return;
  }

  const Field field = action == Action::SEND_POWER ? POWER : action == Action::SEND_LOOK ? LOOK : BRIGHTNESS;
  if (now - this->last_packet_ >= this->settings_.retry_delay_ms)
    this->unreported_ = 0;
  if (this->unreported_ < UINT8_MAX)
    this->unreported_++;
  this->last_packet_ = now;

  // From here on a report of a running loop means this variant
  if (field == LOOK && decode_look(this->wishes_[LOOK].value).kind == Look::COLOR_LOOP)
    this->preset_ = decode_look(this->wishes_[LOOK].value).preset;
  auto mark = [now](Wish &wish) {
    wish.sent = true;
    wish.sent_at = now;
    wish.query = false;
    wish.queried = false;
    wish.doubted = false;
  };
  // What may now show up in a report
  this->packet_++;
  this->in_flight_[field].add(this->wishes_[field].value, this->packet_);
  // A color, temperature or brightness packet also switches on
  if (field != POWER && !(this->has_report_ && this->reported_[POWER] == 1 && this->in_flight_[POWER].count == 0))
    this->in_flight_[POWER].add(1, this->packet_);
  const bool covers_power = field != POWER && this->wishes_[POWER].open && this->wishes_[POWER].value == 1;
  mark(this->wishes_[field]);
  if (covers_power)
    mark(this->wishes_[POWER]);
  if (this->settings_.once) {
    this->wishes_[field].open = false;
    if (covers_power)
      this->wishes_[POWER].open = false;
  }
  this->forget_if_idle_();
}

bool DestinationIntent::first_send(Action action) const {
  if (action != Action::SEND_POWER && action != Action::SEND_LOOK && action != Action::SEND_BRIGHTNESS)
    return false;
  const Field field = action == Action::SEND_POWER ? POWER : action == Action::SEND_LOOK ? LOOK : BRIGHTNESS;
  return this->wishes_[field].open && !this->wishes_[field].sent;
}

bool DestinationIntent::asks_before_sending() const {
  if (!this->stale_ && !this->blocked_())
    return false;
  for (const Wish &wish : this->wishes_) {
    if (wish.open && !wish.sent)
      return true;
  }
  return false;
}

bool DestinationIntent::brightness_is_color() const {
  const Look kind = static_cast<Look>(this->brightness_kind_);
  if (kind == Look::COLOR_LOOP || kind == Look::CANDLE)
    return this->has_brightness_hint_ ? this->brightness_hint_color_ : this->reported_color_mode_;
  return kind == Look::COLOR;
}

ReportValues DestinationIntent::overlay(const ReportValues &reported) const {
  ReportValues values = reported;
  const IntentValues shown = this->shown();
  if (this->wishes_[LOOK].open) {
    values.sequence_mode = shown.look.kind == Look::COLOR_LOOP;
    values.candle_mode = shown.look.kind == Look::CANDLE;
    if (shown.look.kind == Look::WHITE) {
      values.color_mode = false;
      values.temperature = shown.look.temperature;
    } else if (shown.look.kind == Look::COLOR) {
      values.color_mode = true;
      values.red = shown.look.red;
      values.green = shown.look.green;
      values.blue = shown.look.blue;
    }
  }
  if (this->wishes_[BRIGHTNESS].open) {
    (this->brightness_is_color() ? values.color_brightness : values.white_brightness) = shown.brightness;
  }
  if (this->has_open_wishes())
    values.state = shown.power;
  return values;
}

IntentValues DestinationIntent::shown() const {
  uint32_t values[FIELDS];
  for (int f = 0; f < FIELDS; f++)
    values[f] = this->wishes_[f].open ? this->wishes_[f].value : this->reported_[f];
  // A color, temperature or brightness wish also means on
  if (!this->wishes_[POWER].open && (this->wishes_[LOOK].open || this->wishes_[BRIGHTNESS].open))
    values[POWER] = 1;

  IntentValues shown;
  shown.power = values[POWER] != 0;
  shown.look = decode_look(values[LOOK]);
  shown.brightness = values[BRIGHTNESS];
  return shown;
}

}  // namespace awox_mesh
}  // namespace esphome
