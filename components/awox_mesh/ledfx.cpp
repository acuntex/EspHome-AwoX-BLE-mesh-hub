#include "ledfx.h"
#include "mesh_rules.h"

#include <algorithm>
#include <cstdlib>

namespace esphome {
namespace awox_mesh {

static constexpr int GROUP_BASE = 32768;
static constexpr size_t HEADER = 10, TIMECODE = 4;
static constexpr uint8_t VERSION_MASK = 0xC0, VERSION_1 = 0x40, HAS_TIMECODE = 0x10;
// Storage, reply and query: no color data
static constexpr uint8_t NOT_DATA = 0x0E;
static constexpr uint8_t DISPLAY_ID = 1;
static constexpr uint32_t SILENCE_MS = 10000;

std::vector<int> parse_layout(const std::string &text) {
  std::vector<int> destinations;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(',', start);
    if (end == std::string::npos)
      end = text.size();
    std::string token = text.substr(start, end - start);
    start = end + 1;
    token.erase(0, token.find_first_not_of(' '));
    token.erase(token.find_last_not_of(' ') + 1);
    const bool group = !token.empty() && token[0] == 'g';
    if (group)
      token.erase(0, 1);
    if (token.empty() || token.size() > 5 || token.find_first_not_of("0123456789") != std::string::npos)
      return {};
    const int id = std::atoi(token.c_str());
    // Group 0 is every device and 255 the empty slot
    if (id <= 0 || (group ? id >= 255 : id >= GROUP_BASE))
      return {};
    destinations.push_back(group ? GROUP_BASE + id : id);
  }
  return destinations;
}

bool command_disarms(bool armed, int dest, const std::vector<int> &dest_members, const std::vector<int> &layout,
                     const std::vector<int> &devices) {
  if (!armed)
    return false;
  return std::find(layout.begin(), layout.end(), dest) != layout.end() || hits_any(dest, dest_members, devices);
}

bool layout_members(const std::vector<int> &layout, const std::function<std::vector<int>(int)> &members_of_group,
                    std::vector<int> &devices) {
  devices.clear();
  bool complete = !layout.empty();
  for (int dest : layout) {
    if (dest < GROUP_BASE) {
      devices.push_back(dest);
      continue;
    }
    const std::vector<int> members = members_of_group(dest);
    complete = complete && !members.empty();
    devices.insert(devices.end(), members.begin(), members.end());
  }
  return complete;
}

bool has_snapshot(const std::vector<std::pair<int, ReportValues>> &before, int mesh_id) {
  return std::any_of(before.begin(), before.end(),
                     [mesh_id](const std::pair<int, ReportValues> &member) { return member.first == mesh_id; });
}

ReportValues joined_snapshot(bool known, const ReportValues &last_known, const ReportValues &report) {
  if (!known || !report.color_mode || report.sequence_mode || report.candle_mode)
    return report;
  ReportValues before = last_known;
  before.state = report.state;
  return before;
}

static bool lit_plain_color(const ReportValues &values) {
  return values.state && values.color_mode && !values.sequence_mode && !values.candle_mode;
}

static bool same_color(const ReportValues &a, const ReportValues &b) {
  return a.red == b.red && a.green == b.green && a.blue == b.blue && a.color_brightness == b.color_brightness;
}

void seen_before_restoring(PendingRestore &pending, bool known, const ReportValues &report) {
  if (!known || !lit_plain_color(report))
    return;
  pending.has_left = true;
  pending.left = report;
}

Pending pending_restore(const PendingRestore &pending, bool open, bool someone_else, const ReportValues &report) {
  if (someone_else)
    return Pending::DONE;
  if (open)
    return Pending::KEEP;
  if (pending.tries >= RESTORE_TRIES || !pending.has_left || !lit_plain_color(report) ||
      !same_color(pending.left, report))
    return Pending::DONE;
  const bool own = lit_plain_color(pending.before) && same_color(pending.before, report);
  return own ? Pending::DONE : Pending::AGAIN;
}

std::vector<std::pair<int, ReportValues>> take_outside(std::vector<std::pair<int, ReportValues>> &before,
                                                       const std::vector<int> &members) {
  std::vector<std::pair<int, ReportValues>> kept, outside;
  for (const auto &entry : before) {
    const bool member = std::find(members.begin(), members.end(), entry.first) != members.end();
    (member ? kept : outside).push_back(entry);
  }
  before = kept;
  return outside;
}

void LedReceiver::resend() {
  for (Pixel &pixel : this->pixels_)
    pixel.sent = NONE;
}

void LedReceiver::set_layout(const std::vector<int> &destinations) {
  this->destinations_ = destinations;
  this->reset();
}

void LedReceiver::set_rate(int per_second) { this->interval_ms_ = 1000 / std::clamp(per_second, 1, 20); }

void LedReceiver::reset() {
  this->pixels_.assign(this->destinations_.size(), Pixel{});
  this->received_ = false;
  this->sent_ = false;
  this->cursor_ = 0;
}

bool LedReceiver::frame(const uint8_t *packet, size_t size, uint32_t now) {
  if (size < HEADER || (packet[0] & VERSION_MASK) != VERSION_1 || (packet[0] & NOT_DATA) != 0 ||
      packet[3] != DISPLAY_ID)
    return false;
  const size_t header = HEADER + ((packet[0] & HAS_TIMECODE) ? TIMECODE : 0);
  const uint32_t offset = (uint32_t(packet[4]) << 24) | (uint32_t(packet[5]) << 16) | (uint32_t(packet[6]) << 8) |
                          packet[7];
  const size_t length = (size_t(packet[8]) << 8) | packet[9];
  if (size < header + length || offset % 3 != 0)
    return false;
  const uint8_t *data = packet + header;
  if (length < 3 || offset / 3 >= this->pixels_.size())
    return false;
  for (size_t i = 0; i + 3 <= length; i += 3) {
    const size_t pixel = offset / 3 + i / 3;
    if (pixel >= this->pixels_.size())
      break;
    this->pixels_[pixel].wanted = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
  }
  this->frame_at_ = now;
  this->received_ = true;
  return true;
}

bool LedReceiver::streaming(uint32_t now) {
  if (this->received_ && now - this->frame_at_ >= SILENCE_MS)
    this->received_ = false;
  return this->received_;
}

bool LedReceiver::next(uint32_t now, int &destination, uint8_t &red, uint8_t &green, uint8_t &blue) {
  if (!this->streaming(now) || (this->sent_ && now - this->sent_at_ < this->interval_ms_))
    return false;
  for (size_t n = 0; n < this->pixels_.size(); n++) {
    const size_t i = (this->cursor_ + n) % this->pixels_.size();
    Pixel &pixel = this->pixels_[i];
    if (pixel.wanted == pixel.sent)
      continue;
    pixel.sent = pixel.wanted;
    destination = this->destinations_[i];
    red = pixel.wanted >> 16;
    green = pixel.wanted >> 8;
    blue = pixel.wanted;
    this->cursor_ = i + 1;
    this->sent_at_ = now;
    this->sent_ = true;
    return true;
  }
  return false;
}

}  // namespace awox_mesh
}  // namespace esphome
