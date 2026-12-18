#include "mesh_sender.h"

#include "mesh_commands.h"

namespace esphome {
namespace awox_mesh {

static bool is_effect(Look look) { return look == Look::COLOR_LOOP || look == Look::CANDLE; }

// The packet that brings a destination to its wished value
static Packet wish_packet(int dest, const DestinationIntent &intent, Action action) {
  const IntentValues values = intent.shown();
  Packet packet;
  packet.dest = dest;
  if (action == Action::SEND_POWER) {
    packet.command = C_POWER;
    packet.data = {static_cast<char>(values.power), 0, 0};
  } else if (action == Action::SEND_BRIGHTNESS) {
    packet.command = intent.brightness_is_color() ? C_COLOR_BRIGHTNESS : C_WHITE_BRIGHTNESS;
    packet.data = {static_cast<char>(values.brightness)};
  } else if (values.look.kind == Look::WHITE) {
    packet.command = C_WHITE_TEMPERATURE;
    packet.data = {static_cast<char>(values.look.temperature)};
  } else if (values.look.kind == Look::COLOR) {
    packet.command = C_COLOR;
    packet.data = {0x04, static_cast<char>(values.look.red), static_cast<char>(values.look.green),
                   static_cast<char>(values.look.blue)};
  } else {
    packet.command = values.look.kind == Look::CANDLE ? C_CANDLE_MODE : C_SEQUENCE;
    packet.data = {static_cast<char>(values.look.kind == Look::CANDLE ? 0 : values.look.preset)};
  }
  return packet;
}

// 4 bytes, lowest first
static std::string duration_data(uint32_t duration) {
  std::string data;
  for (int shift = 0; shift < 32; shift += 8)
    data.push_back(static_cast<char>((duration >> shift) & 0xff));
  return data;
}

static Packet request_packet(int dest, Request kind, uint32_t argument) {
  Packet packet;
  packet.dest = dest;
  switch (kind) {
    case Request::STATUS:
      packet.command = C_REQUEST_STATUS;
      packet.data = {0x10};
      break;
    case Request::DEVICE_INFO:
      packet.command = COMMAND_DEVICE_INFO_QUERY;
      packet.data = {0x10, 0x00};
      break;
    case Request::GROUPS:
      packet.command = COMMAND_GROUP_ID_QUERY;
      packet.data = {0x0A, 0x01};
      break;
    case Request::POWER_MEASUREMENT:
      packet.command = COMMAND_DEVICE_INFO_QUERY;
      packet.data = {0x10, 0x13};
      break;
    case Request::COLOR_DURATION_QUERY:
      packet.command = COMMAND_DEVICE_INFO_QUERY;
      packet.data = {0x10, 0x01};
      break;
    case Request::FADE_DURATION_QUERY:
      packet.command = COMMAND_DEVICE_INFO_QUERY;
      packet.data = {0x10, 0x02};
      break;
    case Request::SCHEDULE_QUERY: {
      // The slots in the order of ScheduleSlot
      static const char SLOTS[][2] = {{0x07, 0}, {0x07, 8}, {0x07, 1}, {0x07, 15}, {0x08, 0}};
      packet.command = COMMAND_DEVICE_INFO_QUERY;
      packet.data = {0x10, SLOTS[argument % 5][0], SLOTS[argument % 5][1]};
      break;
    }
    case Request::CLOCK_QUERY:
      packet.command = COMMAND_GET_TIME;
      packet.data = {0x10};
      break;
    case Request::SET_GROUP:
      packet.command = COMMAND_SET_GROUP;
      packet.data = {static_cast<char>((argument >> 8) & 1), static_cast<char>(argument & 0xff), static_cast<char>(0x80)};
      break;
    case Request::STORE_SCENE:
    case Request::LOAD_SCENE:
      packet.command = kind == Request::STORE_SCENE ? COMMAND_STORE_SCENE : COMMAND_LOAD_SCENE;
      packet.data = {static_cast<char>(argument)};
      break;
    case Request::FADE_DURATION:
      packet.command = C_SEQUENCE_FADE_DURATION;
      packet.data = duration_data(argument);
      break;
    case Request::COLOR_DURATION:
      packet.command = C_SEQUENCE_COLOR_DURATION;
      packet.data = duration_data(argument);
      break;
  }
  return packet;
}

DestinationIntent &MeshSender::destination(int dest) {
  auto found = this->destinations_.find(dest);
  if (found != this->destinations_.end())
    return found->second;
  IntentSettings settings = this->settings_;
  // A group never reports
  settings.once = dest >= GROUP_DESTINATION && dest != BROADCAST_DESTINATION;
  DestinationIntent &intent = this->destinations_.emplace(dest, DestinationIntent(settings)).first->second;
  if (!this->link_up_)
    intent.link_lost();
  return intent;
}

void MeshSender::request(int dest, Request kind, uint32_t argument) {
  for (Pending &pending : this->requests_) {
    // Schedules are asked slot by slot, each of them waits for itself
    // Changes of different groups wait one by one
    if (pending.dest == dest && pending.kind == kind &&
        (kind != Request::SET_GROUP || (pending.argument & 0xff) == (argument & 0xff)) &&
        ((kind != Request::SCHEDULE_QUERY && kind != Request::STORE_SCENE) || pending.argument == argument)) {
      pending.argument = argument;
      return;
    }
  }
  this->requests_.push_back({dest, kind, argument});
}

static bool is_setting(Request kind) {
  return kind == Request::FADE_DURATION || kind == Request::COLOR_DURATION || kind == Request::STORE_SCENE ||
         kind == Request::LOAD_SCENE || kind == Request::SET_GROUP;
}

bool MeshSender::set_duration(int dest, bool fade, uint32_t milliseconds) {
  const Request query = fade ? Request::FADE_DURATION_QUERY : Request::COLOR_DURATION_QUERY;
  // A question already waiting would be answered with the value from before
  for (auto it = this->requests_.begin(); it != this->requests_.end();)
    it = it->dest == dest && it->kind == query ? this->requests_.erase(it) : it + 1;
  // Without a link a setting would arrive at some later time nobody expects: only ask then
  if (this->link_up_)
    this->request(dest, fade ? Request::FADE_DURATION : Request::COLOR_DURATION, milliseconds);
  this->request(dest, query);
  return this->link_up_;
}

bool MeshSender::set_group(int dest, uint8_t group, bool member) {
  if (!this->link_up_)
    return false;
  this->request(dest, Request::SET_GROUP, group | (member ? 0x100 : 0));
  this->request(dest, Request::GROUPS);
  return true;
}

bool MeshSender::set_scene(int dest, uint8_t scene, bool store) {
  // Like every setting: not for some later time
  if (!this->link_up_)
    return false;
  // Asked again it takes its turn anew
  for (auto it = this->requests_.begin(); it != this->requests_.end();) {
    const bool same = it->dest == dest && it->kind == (store ? Request::STORE_SCENE : Request::LOAD_SCENE) &&
                      (!store || it->argument == scene);
    it = same ? this->requests_.erase(it) : it + 1;
  }
  // A recalled scene replaces what was still wanted of the destination
  if (!store)
    this->destination(dest).drop();
  this->request(dest, store ? Request::STORE_SCENE : Request::LOAD_SCENE, scene);
  return true;
}

void MeshSender::command_overlaps(int dest) {
  for (Pending &pending : this->requests_) {
    if (pending.dest == dest && (pending.kind == Request::STORE_SCENE || pending.kind == Request::LOAD_SCENE))
      pending.before_wishes = true;
  }
}

void MeshSender::command_given(int dest) {
  for (auto it = this->requests_.begin(); it != this->requests_.end();) {
    if (it->dest == dest && it->kind == Request::STORE_SCENE)
      it->before_wishes = true;
    it = it->dest == dest && it->kind == Request::LOAD_SCENE ? this->requests_.erase(it) : it + 1;
  }
}

bool MeshSender::group_change_on_its_way(int dest) const {
  for (const Pending &pending : this->requests_) {
    if (pending.dest == dest && (pending.kind == Request::SET_GROUP || pending.kind == Request::GROUPS))
      return true;
  }
  return false;
}

bool MeshSender::has_requests(int dest) const {
  for (const Pending &pending : this->requests_) {
    const bool diagnostic = pending.kind == Request::COLOR_DURATION_QUERY ||
                            pending.kind == Request::FADE_DURATION_QUERY || pending.kind == Request::SCHEDULE_QUERY ||
                            pending.kind == Request::CLOCK_QUERY;
    if (pending.dest == dest && diagnostic)
      return true;
  }
  return false;
}

void MeshSender::set_link_up(bool up) {
  if (up == this->link_up_)
    return;
  this->link_up_ = up;
  this->ask_all_ = up;
  if (!up) {
    for (auto it = this->requests_.begin(); it != this->requests_.end();)
      it = is_setting(it->kind) ? this->requests_.erase(it) : it + 1;
    for (auto &entry : this->destinations_)
      entry.second.link_lost();
  }
}

void MeshSender::tick(uint32_t now) {
  for (auto &entry : this->destinations_)
    entry.second.tick(now, this->link_up_);
}

// A status request that left answers every question the destination has
void MeshSender::status_sent_(int dest, uint32_t now) {
  for (auto &entry : this->destinations_) {
    if (dest == BROADCAST_DESTINATION || entry.first == dest)
      entry.second.sent(Action::REQUEST_STATUS, now);
  }
  for (auto it = this->requests_.begin(); it != this->requests_.end();) {
    const bool answered = it->kind == Request::STATUS && (dest == BROADCAST_DESTINATION || it->dest == dest);
    it = answered ? this->requests_.erase(it) : it + 1;
  }
}

bool MeshSender::take_wish_(Pass pass, uint32_t now, const std::function<bool(int)> &can_take, Packet &packet) {
  auto it = this->destinations_.upper_bound(this->last_served_);
  for (size_t i = 0; i < this->destinations_.size(); i++, ++it) {
    if (it == this->destinations_.end())
      it = this->destinations_.begin();
    const int dest = it->first;
    DestinationIntent &intent = it->second;
    const Action action = intent.next(now);
    if (action == Action::NONE || !can_take(dest))
      continue;
    // A question that wishes wait for is as urgent as they are
    const Pass belongs = action != Action::REQUEST_STATUS ? (intent.first_send(action) ? Pass::FIRST_SEND : Pass::RESEND)
                         : intent.asks_before_sending()   ? Pass::FIRST_SEND
                                                          : Pass::ASK;
    if (belongs != pass)
      continue;
    this->last_served_ = dest;
    if (action == Action::REQUEST_STATUS) {
      packet = request_packet(dest, Request::STATUS, 0);
      this->status_sent_(dest, now);
      return true;
    }
    // The settings of an effect go before the effect itself
    if (action == Action::SEND_LOOK && is_effect(intent.shown().look.kind)) {
      for (auto pending = this->requests_.begin(); pending != this->requests_.end(); ++pending) {
        if (pending->dest == dest &&
            (pending->kind == Request::FADE_DURATION || pending->kind == Request::COLOR_DURATION)) {
          // The effect is still this destination's turn
          this->last_served_ = dest - 1;
          this->take_request_(pending, now, packet);
          return true;
        }
      }
    }
    packet = wish_packet(dest, intent, action);
    intent.sent(action, now);
    return true;
  }
  return false;
}

void MeshSender::take_request_(std::deque<Pending>::iterator pending, uint32_t now, Packet &packet) {
  const Pending taken = *pending;
  this->requests_.erase(pending);
  packet = request_packet(taken.dest, taken.kind, taken.argument);
  if (taken.kind == Request::STATUS)
    this->status_sent_(taken.dest, now);
}

bool MeshSender::take(uint32_t now, const std::function<bool(int)> &can_take, Packet &packet) {
  if (!this->link_up_)
    return false;
  if (this->ask_all_ && can_take(BROADCAST_DESTINATION)) {
    this->ask_all_ = false;
    packet = request_packet(BROADCAST_DESTINATION, Request::STATUS, 0);
    this->status_sent_(BROADCAST_DESTINATION, now);
    return true;
  }
  // A scene to be stored as things were before newer commands
  for (auto pending = this->requests_.begin(); pending != this->requests_.end(); ++pending) {
    if (pending->before_wishes && can_take(pending->dest)) {
      this->take_request_(pending, now, packet);
      return true;
    }
  }
  for (Pass pass : {Pass::FIRST_SEND, Pass::RESEND, Pass::ASK}) {
    if (this->take_wish_(pass, now, can_take, packet))
      return true;
  }
  // What a user set goes before the questions
  for (bool settings : {true, false}) {
    for (auto pending = this->requests_.begin(); pending != this->requests_.end(); ++pending) {
      if (is_setting(pending->kind) == settings && can_take(pending->dest)) {
        this->take_request_(pending, now, packet);
        return true;
      }
    }
  }
  return false;
}

}  // namespace awox_mesh
}  // namespace esphome
