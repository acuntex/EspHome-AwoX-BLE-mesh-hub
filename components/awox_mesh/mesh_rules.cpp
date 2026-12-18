#include "mesh_rules.h"

#include <algorithm>
#include <iterator>

#include "mesh_sender.h"

namespace esphome {
namespace awox_mesh {

static constexpr uint32_t MAX_SEQUENCE = 0xffffff;
static constexpr size_t ADVERT_SIZE = 6;
static constexpr uint8_t ADVERT_MARK = 0x10;
static constexpr uint8_t MAX_FAILURES = 6;
static constexpr uint32_t BACK_OFF_MS = 20000;
static constexpr uint32_t BACK_OFF_ALONE_MS = 5000;
// A link that lasted this long counts as one that held
static constexpr uint32_t STABLE_LINK_MS = 10000;
// Time after the last device came online before its status is asked again
static constexpr uint32_t STATUS_CHECK_AFTER_ONLINE_MS = 3000;
static constexpr uint32_t INFO_REPEAT_MS = 5000;
static constexpr uint8_t GROUP_INFO_REQUESTS = 5;
static constexpr uint32_t GROUP_INFO_LATER_MS = 60000;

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

uint8_t failures_after_link(uint8_t failures, bool paired, uint32_t paired_for_ms) {
  return paired && paired_for_ms >= STABLE_LINK_MS ? 0 : one_more_failure(failures);
}

bool may_connect_again(uint8_t failures, uint32_t since_failure, bool has_active_connection) {
  return since_failure >= failures * (has_active_connection ? BACK_OFF_MS : BACK_OFF_ALONE_MS);
}

bool status_check_due(bool pending, uint32_t since_online_ms, bool show) {
  return pending && !show && since_online_ms >= STATUS_CHECK_AFTER_ONLINE_MS;
}

static constexpr uint8_t GROUP_REPAIRS_AN_HOUR = 3;

GroupRepair group_repair(const std::vector<uint8_t> &kept, const uint8_t *reported, size_t count, uint8_t repairs,
                         bool on_its_way, bool show) {
  GroupRepair repair;
  repair.from_before = on_its_way && !kept.empty();
  repair.unsettled = repair.from_before;
  if (on_its_way || repairs >= GROUP_REPAIRS_AN_HOUR)
    return repair;
  for (uint8_t group : kept) {
    bool has = false;
    for (size_t i = 0; i < count; i++)
      has = has || reported[i] == group;
    if (!has)
      repair.add.push_back(group);
  }
  if (show) {
    repair.after_show = !repair.add.empty();
    repair.add.clear();
  }
  repair.unsettled = !repair.add.empty();
  return repair;
}

bool device_info_due(bool identified, bool groups_known, uint8_t requests, uint32_t requested_at, uint32_t now) {
  // Asked a few times quickly and then now and then: not every device answers, and a mesh id may be no device at all
  const uint32_t pause = requests >= GROUP_INFO_REQUESTS ? GROUP_INFO_LATER_MS : INFO_REPEAT_MS;
  return (!identified || !groups_known) && requested_at > 0 && now - requested_at > pause;
}

std::vector<int> replaced_by_group_command(int group_id, const std::vector<int> &members, const std::vector<int> &all) {
  return group_id != 0 && !members.empty() ? members : all;
}

uint32_t next_sequence(uint32_t sequence) { return sequence >= MAX_SEQUENCE ? 1 : sequence + 1; }

bool may_be_entry(const uint8_t *data, size_t size) {
  // Passive and active scans start the same way: product, 0x10, four address bytes (measured)
  if (size < ADVERT_SIZE || data[1] != ADVERT_MARK)
    return true;
  // Remotes (RCUm, ERCUm, ERCU-Wm) and the motion sensor (EPIRm)
  return data[0] != 0x20 && data[0] != 0x28 && data[0] != 0x6D && data[0] != 0x58;
}

std::string time_data(int year, int month, int day, int hour, int minute, int second) {
  return {static_cast<char>(year & 0xff), static_cast<char>((year >> 8) & 0xff), static_cast<char>(month),
          static_cast<char>(day),         static_cast<char>(hour),              static_cast<char>(minute),
          static_cast<char>(second)};
}

std::vector<int> touched_by_command(int dest, const std::vector<int> &groups) {
  std::vector<int> touched{dest};
  for (int group : groups)
    touched.push_back(GROUP_DESTINATION + group);
  touched.push_back(GROUP_DESTINATION);
  return touched;
}

bool hits_any(int dest, const std::vector<int> &members, const std::vector<int> &devices) {
  if (dest == GROUP_DESTINATION)
    return !devices.empty();
  const std::vector<int> reached = dest > GROUP_DESTINATION ? members : std::vector<int>{dest};
  for (int id : reached) {
    if (has(devices, id))
      return true;
  }
  return false;
}

}  // namespace awox_mesh
}  // namespace esphome
