#include "group_state.h"

namespace esphome {
namespace awox_mesh {

static bool same_look_of(const ReportValues &a, const ReportValues &b) {
  if (a.color_mode != b.color_mode || a.sequence_mode != b.sequence_mode || a.candle_mode != b.candle_mode)
    return false;
  if (a.color_mode)
    return a.color_brightness == b.color_brightness && a.red == b.red && a.green == b.green && a.blue == b.blue;
  return a.white_brightness == b.white_brightness && a.temperature == b.temperature;
}

GroupState combine_members(const std::vector<MemberState> &members) {
  bool any_online = false;
  for (const MemberState &member : members)
    any_online = any_online || member.online;

  GroupState group;
  group.online = any_online;
  bool first = true;
  for (const MemberState &member : members) {
    // An unreachable member keeps its last state and would hold the group "on" for ever
    if (any_online && !member.online)
      continue;
    group.state = group.state || member.values.state;
    group.reported = group.reported || member.reported;
    if (first) {
      first = false;
      group.same_look = true;
      group.values = member.values;
    } else if (!same_look_of(group.values, member.values)) {
      group.same_look = false;
    }
  }
  group.reported = group.reported && group.same_look;
  group.values.state = group.state;
  return group;
}

ReportValues apply_command(ReportValues values, const Command &command) {
  if (command.has_power)
    values.state = command.power;
  if (command.has_look) {
    values.sequence_mode = command.look.kind == Look::COLOR_LOOP;
    values.candle_mode = command.look.kind == Look::CANDLE;
    if (command.look.kind == Look::WHITE) {
      values.color_mode = false;
      values.temperature = command.look.temperature;
    } else if (command.look.kind == Look::COLOR) {
      values.color_mode = true;
      values.red = command.look.red;
      values.green = command.look.green;
      values.blue = command.look.blue;
    }
  }
  if (command.has_brightness) {
    const bool color = command.has_brightness_look ? command.brightness_look == Look::COLOR : values.color_mode;
    (color ? values.color_brightness : values.white_brightness) = command.brightness;
  }
  return values;
}

Command restoring_command(const ReportValues &values) {
  Command command;
  command.has_power = true;
  command.power = values.state;
  if (!values.state)
    return command;
  command.has_look = true;
  if (values.sequence_mode || values.candle_mode) {
    command.look.kind = values.candle_mode ? Look::CANDLE : Look::COLOR_LOOP;
    return command;
  }
  if (values.color_mode) {
    command.look.kind = Look::COLOR;
    command.look.red = values.red;
    command.look.green = values.green;
    command.look.blue = values.blue;
  } else {
    command.look.temperature = values.temperature;
  }
  command.has_brightness = true;
  command.brightness = values.color_mode ? values.color_brightness : values.white_brightness;
  command.has_brightness_look = true;
  command.brightness_look = command.look.kind;
  return command;
}

Command on_top_of(const Command &base, const Command &command) {
  Command result = command;
  if (command.has_power && !command.power)
    return result;
  const bool other_look = command.has_look && base.has_look && command.look.kind != base.look.kind;
  if (!result.has_look && base.has_look) {
    result.has_look = true;
    result.look = base.look;
  }
  if (!result.has_brightness && base.has_brightness && !other_look) {
    result.has_brightness = true;
    result.brightness = base.brightness;
    result.has_brightness_look = base.has_brightness_look;
    result.brightness_look = base.brightness_look;
  }
  return result;
}

}  // namespace awox_mesh
}  // namespace esphome
