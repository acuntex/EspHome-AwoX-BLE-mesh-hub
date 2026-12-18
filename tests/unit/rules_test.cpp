// Regression tests for faults of connection handling that were fixed before there was a way to test them
#include "check.h"
#include "mesh_rules.h"

#include <string>

using namespace esphome::awox_mesh;

static void test_the_link_that_has_a_device_sends_to_it() {
  const std::vector<LinkView> links = {{true, {1, 2}}, {true, {3}}, {false, {4}}};
  CHECK(link_takes(links, 0, 2) && !link_takes(links, 1, 2));
  CHECK(link_takes(links, 1, 3) && !link_takes(links, 0, 3));
  // Nobody paired has it: any link may
  CHECK(link_takes(links, 0, 9) && link_takes(links, 1, 9));
  CHECK(link_takes(links, 0, 4) && link_takes(links, 1, 4));
  CHECK(link_takes(links, 0, 0xffff) && link_takes(links, 1, 0xffff));
}

static void test_of_overlapping_connections_the_smaller_one_goes() {
  CHECK(overlapping_link_to_drop({1, 2}, {3}) == -1);
  CHECK(overlapping_link_to_drop({1, 2, 3}, {3}) == 1);
  CHECK(overlapping_link_to_drop({3}, {1, 2, 3}) == 0);
  CHECK(overlapping_link_to_drop({1, 3}, {2, 3}) == 0);
  CHECK(overlapping_link_to_drop({}, {}) == -1);
}

// Fault: another connection's stale link kept a device online, and dropping a doubled link took shared devices offline
static void test_which_devices_go_offline_with_a_connection() {
  CHECK((devices_lost({1, 2}, {2}, false) == std::vector<int>{1, 2}));
  CHECK((devices_lost({1, 2}, {2}, true) == std::vector<int>{1}));
  CHECK(devices_lost({}, {1}, false).empty());
}

// Fault: a device that can not be paired held the only slot again and again
static void test_back_off_after_failed_attempts() {
  CHECK(one_more_failure(0) == 1 && one_more_failure(5) == 6 && one_more_failure(6) == 6);
  CHECK(may_connect_again(0, 0, true));
  CHECK(!may_connect_again(1, 19999, true) && may_connect_again(1, 20000, true));
  // Sooner while nothing else is connected
  CHECK(!may_connect_again(1, 4999, false) && may_connect_again(1, 5000, false));
  CHECK(!may_connect_again(6, 119999, true) && may_connect_again(6, 120000, true));
}

// Fault: a link that paired and died seconds later was tried again at once, each time, others never got a turn
static void test_a_short_lived_link_counts_as_a_failed_attempt() {
  // Never paired
  CHECK(failures_after_link(0, false, 0) == 1);
  CHECK(failures_after_link(6, false, 0) == 6);
  // Paired, gone within seconds
  CHECK(failures_after_link(0, true, 0) == 1);
  CHECK(failures_after_link(2, true, 9999) == 3);
  // It held: whatever went wrong before is forgotten
  CHECK(failures_after_link(3, true, 10000) == 0);
  CHECK(failures_after_link(0, true, 3600000) == 0);
  // With one connection: the third short link in a row waits three times as long
  uint8_t third = 0;
  for (int i = 0; i < 3; i++)
    third = failures_after_link(third, true, 500);
  CHECK(third == 3 && !may_connect_again(third, 14999, false) && may_connect_again(third, 15000, false));
  // After one that held nothing is waited for, whenever the last failure was
  CHECK(may_connect_again(failures_after_link(third, true, 10000), 0, false));
}

// Fault: a lost group report was never asked for again
static void test_when_to_ask_a_device_again() {
  CHECK(!device_info_due(false, false, 0, 0, 100000));  // never asked: the first request is not a repeat
  CHECK(!device_info_due(false, false, 1, 1000, 6000));
  CHECK(device_info_due(false, false, 1, 1000, 6001));
  // Product unknown: a few times quickly, then now and then. Fault: a mesh id nothing ever answered for was asked
  // every five seconds for ever.
  CHECK(device_info_due(false, true, 4, 1000, 6001));
  CHECK(!device_info_due(false, true, 5, 1000, 6001));
  CHECK(!device_info_due(false, false, 200, 1000, 61000));
  CHECK(device_info_due(false, false, 200, 1000, 61001));
  CHECK(device_info_due(true, false, 4, 1000, 6001));    // groups missing: a few times
  CHECK(!device_info_due(true, false, 5, 1000, 6001));
  // Fault (2026-12-05): after the few tries the groups of a panel stayed unknown until a reboot, and a show on its
  // group did not restore it
  CHECK(!device_info_due(true, false, 5, 1000, 61000));
  CHECK(device_info_due(true, false, 5, 1000, 61001));
  CHECK(device_info_due(true, false, 255, 1000, 61001));
  CHECK(!device_info_due(true, true, 1, 1000, 6001));
  // The clock wraps
  CHECK(device_info_due(false, false, 1, 0xfffff000, 2000));
}

// Fault (measured 2026-12-05): a panel that was offline for a moment when a show started was not restored
static void test_whose_state_a_show_keeps() {
  CHECK(worth_capturing(true, true, 0));
  CHECK(worth_capturing(true, false, 3000));    // dropped out for a moment
  CHECK(!worth_capturing(true, false, 60001));  // long gone, for example switched off at the wall
  CHECK(!worth_capturing(false, true, 0));      // nothing to give back
}

static void test_which_commands_a_group_command_replaces() {
  CHECK((replaced_by_group_command(3, {1, 2}, {1, 2, 4}) == std::vector<int>{1, 2}));
  CHECK((replaced_by_group_command(3, {}, {1, 2, 4}) == std::vector<int>{1, 2, 4}));
  CHECK((replaced_by_group_command(0, {1}, {1, 2, 4}) == std::vector<int>{1, 2, 4}));
}

// The app counts packets in 3 bytes
static void test_the_packet_counter() {
  CHECK(next_sequence(1) == 2 && next_sequence(0xffff) == 0x10000);
  CHECK(next_sequence(0xffffff) == 1);
}

// The app never enters the mesh through a remote or a sensor, they sleep
static void test_remotes_and_sensors_are_no_way_into_the_mesh() {
  // What a passive scan shows (measured): product, 0x10, four address bytes
  const uint8_t panel[] = {0x30, 0x10, 0x11, 0x22, 0x33, 0x44};
  CHECK(may_be_entry(panel, sizeof(panel)));
  for (uint8_t product : {0x20, 0x28, 0x6D, 0x58}) {
    const uint8_t passive[] = {product, 0x10, 0x11, 0x22, 0x33, 0x44};
    CHECK(!may_be_entry(passive, sizeof(passive)));
    // The long form of an active scan (measured on a panel) starts the same way, firmware and mesh id follow
    const uint8_t full[] = {product, 0x10, 1, 2, 3, 4, 2, 2, 6, 0x4B, 0x12, 0x0B};
    CHECK(!may_be_entry(full, sizeof(full)));
  }
  // Bytes further on that look like a remote's product must not count
  const uint8_t full_panel[] = {0x25, 0x10, 3, 4, 5, 6, 0x28, 0x00, 0x20, 0x6D, 0x12, 0x0B};
  CHECK(may_be_entry(full_panel, sizeof(full_panel)));
  // Anything not understood is allowed, as before
  const uint8_t odd[] = {0x28, 0x00, 1};
  CHECK(may_be_entry(odd, sizeof(odd)) && may_be_entry(nullptr, 0));
}

// As the app writes it (read in the app): year lowest byte first, then month, day, hour, minute, second
static void test_the_time_packet() {
  const std::string data = time_data(2026, 12, 5, 8, 30, 15);
  CHECK(data == std::string({static_cast<char>(0xEA), 0x07, 12, 5, 8, 30, 15}));
}

// Fault: a scene waiting for a member or its group was overtaken by a command to the other one
static void test_which_destinations_a_command_touches() {
  CHECK((touched_by_command(7, {3, 9}) == std::vector<int>{7, 0x8003, 0x8009, 0x8000}));
}

// Fault: a command through another group that has a disco panel did not stop the disco
static void test_what_hits_a_disco() {
  const std::vector<int> disco = {1, 2, 3};
  CHECK(hits_any(2, {}, disco) && !hits_any(9, {}, disco));
  CHECK(hits_any(0x8000, {}, disco));
  CHECK(hits_any(0x8005, {3, 9}, disco) && !hits_any(0x8005, {9}, disco));
}

// The status of all, asked again a moment after a device came online, would add its answers to the packets of a show
static void test_the_status_after_coming_online_waits_for_a_show() {
  CHECK(!status_check_due(false, 60000, false));
  CHECK(!status_check_due(true, 2999, false));
  CHECK(status_check_due(true, 3000, false));
  // During a show and the moment after it: later
  CHECK(!status_check_due(true, 60000, true));
}

// Fault (measured 2026-12-18): linking a remote in the app took the panel out of the groups the hub had put it in
// (200 and its floor), and disco, LedFx and floor commands skipped it until someone added them by hand
static void test_groups_of_ours_a_device_lost_are_added_again() {
  const uint8_t after_linking[] = {10, 18};
  CHECK((group_repair({200, 202}, after_linking, 2, 0, false, false).add == std::vector<uint8_t>{200, 202}));
  const uint8_t one_arrived[] = {10, 18, 202};
  CHECK((group_repair({200, 202}, one_arrived, 3, 1, false, false).add == std::vector<uint8_t>{200}));
  const uint8_t complete[] = {10, 18, 200, 202};
  CHECK(group_repair({200, 202}, complete, 4, 0, false, false).add.empty());
  // Nothing of ours configured: the groups of a device are not the hub's business
  CHECK(group_repair({}, after_linking, 2, 0, false, false).add.empty());
  // A device that does not take a group (its table is full) is not asked for ever: a few times an hour
  CHECK(!group_repair({200, 202}, after_linking, 2, 2, false, false).add.empty());
  CHECK(group_repair({200, 202}, after_linking, 2, 3, false, false).add.empty());
  // A device in no group at all
  CHECK((group_repair({200}, nullptr, 0, 0, false, false).add == std::vector<uint8_t>{200}));
}

// Found in review: a group missing during a show stayed missing until the next hourly read
static void test_a_group_missing_during_a_show_is_asked_for_after_it() {
  const uint8_t after_linking[] = {10, 18};
  // Not into a show, whose packets the writes and the answers would compete with
  const GroupRepair during = group_repair({200, 202}, after_linking, 2, 0, false, true);
  CHECK(during.add.empty() && during.after_show);
  // Nothing missing, or nothing left to try this hour: no question after the show either
  const uint8_t complete[] = {10, 18, 200, 202};
  CHECK(!group_repair({200, 202}, complete, 4, 0, false, true).after_show);
  CHECK(!group_repair({200, 202}, after_linking, 2, 3, false, true).after_show);
  CHECK(!group_repair({200, 202}, after_linking, 2, 0, false, false).after_show);
}

// Found in review: a second copy of a report, or the answer to an earlier question, arrived while the repair of the
// first was on its way and used up the repairs of the hour
static void test_a_report_from_before_the_repair_is_not_answered() {
  const uint8_t after_linking[] = {10, 18};
  const GroupRepair waiting = group_repair({200, 202}, after_linking, 2, 1, true, false);
  CHECK(waiting.add.empty() && waiting.from_before);
  // Found in the next review: such a report took back the question after the show that an earlier one had asked
  // for. It says nothing, also not that nothing is missing.
  CHECK(group_repair({200, 202}, after_linking, 2, 1, true, true).from_before);
  CHECK(!group_repair({200, 202}, after_linking, 2, 1, false, false).from_before);
  CHECK(!group_repair({200, 202}, after_linking, 2, 1, false, true).from_before);
  // Nothing of ours configured: nothing to wait for
  CHECK(!group_repair({}, after_linking, 2, 0, true, false).from_before);
}

// Found in review: the answer after a repair can get lost like any report, and nothing asked again within the hour
static void test_groups_are_asked_for_until_an_answer_settles_them() {
  const uint8_t after_linking[] = {10, 18};
  const uint8_t complete[] = {10, 18, 200, 202};
  // A repair was written: whether it arrived is not known yet
  CHECK(group_repair({200, 202}, after_linking, 2, 0, false, false).unsettled);
  // A report from before a change or a question, also when nothing is left to try this hour
  CHECK(group_repair({200, 202}, complete, 4, 0, true, false).unsettled);
  CHECK(group_repair({200, 202}, after_linking, 2, 3, true, false).unsettled);
  // Settled: all there, or the device did not take them and is left alone for this hour
  CHECK(!group_repair({200, 202}, complete, 4, 0, false, false).unsettled);
  CHECK(!group_repair({200, 202}, after_linking, 2, 3, false, false).unsettled);
  // During a show nothing is written, the question after it is the one that follows
  CHECK(!group_repair({200, 202}, after_linking, 2, 0, false, true).unsettled);
  CHECK(!group_repair({}, after_linking, 2, 0, true, false).unsettled);
}

void run_rules_tests() {
  test_groups_are_asked_for_until_an_answer_settles_them();
  test_groups_of_ours_a_device_lost_are_added_again();
  test_a_group_missing_during_a_show_is_asked_for_after_it();
  test_a_report_from_before_the_repair_is_not_answered();
  test_the_status_after_coming_online_waits_for_a_show();
  test_whose_state_a_show_keeps();
  test_what_hits_a_disco();
  test_which_destinations_a_command_touches();
  test_the_time_packet();
  test_the_packet_counter();
  test_remotes_and_sensors_are_no_way_into_the_mesh();
  test_the_link_that_has_a_device_sends_to_it();
  test_of_overlapping_connections_the_smaller_one_goes();
  test_which_devices_go_offline_with_a_connection();
  test_a_short_lived_link_counts_as_a_failed_attempt();
  test_back_off_after_failed_attempts();
  test_when_to_ask_a_device_again();
  test_which_commands_a_group_command_replaces();
}
