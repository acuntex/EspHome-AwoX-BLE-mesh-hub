// What a group shows. No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#include <vector>

#include "mesh_intent.h"
#include "mesh_report.h"

namespace esphome {
namespace awox_mesh {

struct MemberState {
  bool online = false;
  bool reported = false;
  ReportValues values{};
};

struct GroupState {
  bool online = false;
  bool state = false;
  // The members that count agree, `values` is their look
  bool same_look = false;
  // And at least one of them reported it
  bool reported = false;
  ReportValues values{};
};

// Offline members keep their last state and only count while none is online
GroupState combine_members(const std::vector<MemberState> &members);

// What a group command changes of the values a group shows
ReportValues apply_command(ReportValues values, const Command &command);

// The command that brings a device back to these reported values
Command restoring_command(const ReportValues &values);

// `command` with what it does not say taken from `base`
Command on_top_of(const Command &base, const Command &command);

}  // namespace awox_mesh
}  // namespace esphome
