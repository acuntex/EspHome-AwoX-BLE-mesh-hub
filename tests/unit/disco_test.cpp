#include "check.h"
#include "disco.h"

using esphome::awox_mesh::Disco;

static void test_colors_at_the_chosen_rate() {
  Disco d;
  uint8_t r, g, b;
  CHECK(!d.next(1000, r, g, b));
  d.set_rate(10);
  d.start(1000);
  CHECK(d.next(1000, r, g, b) && r == 255 && g == 0 && b == 0);
  CHECK(!d.next(1099, r, g, b));
  CHECK(d.next(1100, r, g, b) && g > 0);
  d.set_rate(5);
  CHECK(!d.next(1299, r, g, b) && d.next(1300, r, g, b));
  d.stop();
  CHECK(!d.running() && !d.next(9000, r, g, b));
}

static void test_the_rainbow_goes_round() {
  Disco d;
  d.start(0);
  bool red = false, green = false, blue = false;
  uint8_t r, g, b;
  for (uint32_t now = 0; now < 4000; now += 200) {
    CHECK(d.next(now, r, g, b));
    red = red || (r == 255 && g == 0 && b == 0);
    green = green || (g == 255 && r < 60 && b < 60);
    blue = blue || (b == 255 && r < 60 && g < 60);
    CHECK(r == 255 || g == 255 || b == 255);
  }
  CHECK(red && green && blue);
}

static void test_rates_are_kept_in_bounds() {
  Disco d;
  uint8_t r, g, b;
  d.set_rate(1000);
  d.start(0);
  d.next(0, r, g, b);
  CHECK(!d.next(49, r, g, b) && d.next(50, r, g, b));
  d.set_rate(0);  // at least one per second
  CHECK(!d.next(1049, r, g, b) && d.next(1050, r, g, b));
}

static void test_auto_off() {
  Disco d;
  d.start(1000);
  CHECK(!d.expired(1000 + 3600000));  // never by default
  d.set_auto_off(2);
  CHECK(!d.expired(120999) && d.expired(121000));
  d.set_auto_off(0);
  CHECK(!d.expired(0xffffffff));
  // The clock wraps
  d.set_auto_off(1);
  d.start(0xfffff000);
  CHECK(!d.expired(50000) && d.expired(60000));
}

void run_disco_tests() {
  test_colors_at_the_chosen_rate();
  test_the_rainbow_goes_round();
  test_rates_are_kept_in_bounds();
  test_auto_off();
}
