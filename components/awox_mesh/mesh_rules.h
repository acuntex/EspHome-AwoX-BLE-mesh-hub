// Decisions about links, connecting and queries. No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome {
namespace awox_mesh {

// What a connection slot has linked
struct LinkView {
  bool paired = false;
  std::vector<int> linked;  // sorted mesh ids
};

// Whether the slot `self` is the one to send to `dest`: a paired slot that has it linked goes first, without one any link takes it
bool link_takes(const std::vector<LinkView> &links, size_t self, int dest);

// Of two connections reaching the same devices the one to drop: 0 or 1, -1 when they share none
int overlapping_link_to_drop(const std::vector<int> &first, const std::vector<int> &second);

// The devices that go offline with a released connection. With keep_shared the hub drops a working link itself, then
// those linked elsewhere stay online.
std::vector<int> devices_lost(const std::vector<int> &linked, const std::vector<int> &linked_elsewhere,
                              bool keep_shared);

// Connection attempts that never got to pairing, counted up to a limit
uint8_t one_more_failure(uint8_t failures);

// The count once a link to a device is gone. One that never paired, or was gone again within seconds of pairing,
// is one more failed attempt: tried again at once it would keep the slot from devices that hold. One that held
// starts anew.
uint8_t failures_after_link(uint8_t failures, bool paired, uint32_t paired_for_ms);

// Whether a device may be tried again, `since_failure` in milliseconds
bool may_connect_again(uint8_t failures, uint32_t since_failure, bool has_active_connection);

// Whether to ask for the status of all now, a moment after a device came online (it may have reported before it had
// its power-on state). Not while a show runs or settles: the answers of all would compete with its packets.
bool status_check_due(bool pending, uint32_t since_online_ms, bool show);

// What a group report of a device means for the groups the hub keeps it in (`keep_groups`): the app takes a device
// out of the groups it does not know when a remote is linked.
struct GroupRepair {
  // To be added now
  std::vector<uint8_t> add;
  // Some are missing, but a show runs: its groups are to be asked for again when the show is over
  bool after_show = false;
  // The report is from before a change or a question that is on its way: it says nothing, the answer to that
  // question does
  bool from_before = false;
  // What the device has is not known for sure (a repair is written, or the report is from before): its groups are
  // asked for again until an answer settles it, that answer can get lost like any report
  bool unsettled = false;
};
// `repairs` counts the reports this hour that were answered with writes: a device that does not take a group is not
// written to for ever. `on_its_way`: a change of its groups or the question after it still waits to be sent, so this
// report is from before it.
GroupRepair group_repair(const std::vector<uint8_t> &kept, const uint8_t *reported, size_t count, uint8_t repairs,
                         bool on_its_way, bool show);

// Whether product and groups of a device should be asked for again
bool device_info_due(bool identified, bool groups_known, uint8_t requests, uint32_t requested_at, uint32_t now);

// Whether a show keeps the state of a device to give it back: one that has told its state and is online or was a
// minute ago (panels drop out for seconds)
inline bool worth_capturing(bool reported, bool online, uint32_t offline_for_ms) {
  return reported && (online || offline_for_ms <= 60000);
}

// The devices whose open commands a group command replaces: the members, all when they are not known or for group 0
std::vector<int> replaced_by_group_command(int group_id, const std::vector<int> &members, const std::vector<int> &all);

// The number of the next packet: 3 bytes, never 0
uint32_t next_sequence(uint32_t sequence);

// Whether a device with this manufacturer data (company 0x0160, without the company id) may be connected to:
// remotes and sensors may not, they sleep
bool may_be_entry(const uint8_t *data, size_t size);

// Data of the packet that sets the clock of the devices, local time
std::string time_data(int year, int month, int day, int hour, int minute, int second);

// The destinations a command to a device touches: itself, its groups and group 0, which is everyone
std::vector<int> touched_by_command(int dest, const std::vector<int> &groups);

// Whether a command to `dest` reaches one of `devices`; `members` are those of `dest` when it is a group
bool hits_any(int dest, const std::vector<int> &members, const std::vector<int> &devices);

}  // namespace awox_mesh
}  // namespace esphome
