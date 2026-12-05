#include "mesh_rules.h"

#include <algorithm>
#include <iterator>

#include "mesh_sender.h"

namespace esphome {
namespace awox_mesh {

static constexpr uint32_t MAX_SEQUENCE = 0xffffff;
static constexpr size_t SHORT_ADVERT = 6;
static constexpr uint8_t SHORT_ADVERT_MARK = 0x10;
static constexpr size_t LONG_ADVERT = 8;
static constexpr uint8_t MAX_FAILURES = 6;
static constexpr uint32_t BACK_OFF_MS = 20000;
static constexpr uint32_t BACK_OFF_ALONE_MS = 5000;
static constexpr uint32_t INFO_REPEAT_MS = 5000;
static constexpr uint8_t GROUP_INFO_REQUESTS = 5;

static bool has(const std::vector<int> &ids, int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

bool link_takes(const std::vector<LinkView> &links, size_t self, int dest) {
  if (dest == BROADCAST_DESTINATION)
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

uint32_t next_sequence(uint32_t sequence) { return sequence >= MAX_SEQUENCE ? 1 : sequence + 1; }

bool may_be_entry(const uint8_t *data, size_t size) {
  uint8_t product;
  if (size == SHORT_ADVERT && data[1] == SHORT_ADVERT_MARK) {
    product = data[0];  // what a passive scan shows: product, 0x10, address
  } else if (size >= LONG_ADVERT && data[7] == 0) {
    product = data[6];  // what the app reads: address, product in two bytes, firmware, state
  } else {
    return true;
  }
  // Remotes (RCUm, ERCUm, ERCU-Wm) and the motion sensor (EPIRm)
  return product != 0x20 && product != 0x28 && product != 0x6D && product != 0x58;
}

std::string time_data(int year, int month, int day, int hour, int minute, int second) {
  return {static_cast<char>(year & 0xff), static_cast<char>((year >> 8) & 0xff), static_cast<char>(month),
          static_cast<char>(day),         static_cast<char>(hour),              static_cast<char>(minute),
          static_cast<char>(second)};
}

}  // namespace awox_mesh
}  // namespace esphome
