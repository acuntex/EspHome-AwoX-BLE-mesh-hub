#include "mesh_rules.h"

#include <algorithm>
#include <iterator>

namespace esphome {
namespace awox_mesh {

static constexpr int BROADCAST = 0xffff;
static constexpr uint8_t MAX_FAILURES = 6;
static constexpr uint32_t BACK_OFF_MS = 20000;
static constexpr uint32_t BACK_OFF_ALONE_MS = 5000;
static constexpr uint32_t INFO_REPEAT_MS = 5000;
static constexpr uint8_t GROUP_INFO_REQUESTS = 5;

static bool has(const std::vector<int> &ids, int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

bool link_takes(const std::vector<LinkView> &links, size_t self, int dest) {
  if (dest == BROADCAST)
    return true;
  bool linked_elsewhere = false;
  for (size_t i = 0; i < links.size(); i++) {
    if (!links[i].paired || !has(links[i].linked, dest))
      continue;
    if (i == self)
      return true;
    linked_elsewhere = true;
  }
  return !linked_elsewhere;
}

int overlapping_link_to_drop(const std::vector<int> &first, const std::vector<int> &second) {
  std::vector<int> shared;
  std::set_intersection(first.begin(), first.end(), second.begin(), second.end(), std::back_inserter(shared));
  if (shared.empty())
    return -1;
  return first.size() > second.size() ? 1 : 0;
}

std::vector<int> devices_lost(const std::vector<int> &linked, const std::vector<int> &linked_elsewhere,
                              bool keep_shared) {
  std::vector<int> lost;
  for (int id : linked) {
    if (!keep_shared || !has(linked_elsewhere, id))
      lost.push_back(id);
  }
  return lost;
}

uint8_t one_more_failure(uint8_t failures) { return failures < MAX_FAILURES ? failures + 1 : failures; }

bool may_connect_again(uint8_t failures, uint32_t since_failure, bool has_active_connection) {
  return since_failure >= failures * (has_active_connection ? BACK_OFF_MS : BACK_OFF_ALONE_MS);
}

bool device_info_due(bool identified, bool groups_known, uint8_t requests, uint32_t requested_at, uint32_t now) {
  const bool missing = !identified || (!groups_known && requests < GROUP_INFO_REQUESTS);
  return missing && requested_at > 0 && now - requested_at > INFO_REPEAT_MS;
}

std::vector<int> replaced_by_group_command(int group_id, const std::vector<int> &members, const std::vector<int> &all) {
  return group_id != 0 && !members.empty() ? members : all;
}

}  // namespace awox_mesh
}  // namespace esphome
