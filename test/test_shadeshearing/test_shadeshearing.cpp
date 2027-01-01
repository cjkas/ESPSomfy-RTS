// Which shades a remote's frame reaches, from stand-ins for the shade model's
// arrays: with a fault, the radio drops the waiting jobs for the same shades.
#include <unity.h>
#include <initializer_list>
#include "ShadesHearing.h"

struct Remote {
  uint32_t address = 0;
  uint32_t getRemoteAddress() const { return this->address; }
};
struct Shade : Remote {
  uint8_t id = 255;
  Remote linkedRemotes[3];
  uint8_t getShadeId() const { return this->id; }
};
struct Group : Remote {
  uint8_t id = 255;
  uint8_t linkedShades[3] = {};
  uint8_t getGroupId() const { return this->id; }
};
static Shade shades[32];
static Group groups[2];

// Shades 1, 3 and 32 in slots 0, 2 and 31, and a group of 1 and 32.
void setUp() {
  for(Shade &s : shades) s = Shade();
  for(Group &g : groups) g = Group();
  for(uint8_t id : {1, 3, 32}) {
    shades[id - 1].id = id;
    shades[id - 1].address = 0x1000 + id;
  }
  shades[2].linkedRemotes[1].address = 0xAAAA;
  groups[1].id = 2;
  groups[1].address = 0x2002;
  groups[1].linkedShades[0] = 1;
  groups[1].linkedShades[1] = 32;
}
void tearDown() {}

static uint32_t hearing(uint32_t address) { return shadesHearing(shades, groups, address); }

static void test_a_shade_hears_its_own_remote() {
  TEST_ASSERT_EQUAL_HEX32(0x00000001, hearing(0x1001));
  TEST_ASSERT_EQUAL_HEX32(0x80000000, hearing(0x1020));
}
static void test_a_shade_hears_its_linked_remotes() {
  TEST_ASSERT_EQUAL_HEX32(0x00000004, hearing(0xAAAA));
  // One linked to two shades.
  shades[0].linkedRemotes[2].address = 0xAAAA;
  TEST_ASSERT_EQUAL_HEX32(0x00000005, hearing(0xAAAA));
}
static void test_a_group_is_heard_by_its_shades() {
  TEST_ASSERT_EQUAL_HEX32(0x80000001, hearing(0x2002));
}
static void test_a_group_with_a_shade_that_is_gone() {
  shades[31].id = 255;
  TEST_ASSERT_EQUAL_HEX32(0x00000001, hearing(0x2002));
}
static void test_a_linked_remote_with_a_groups_address() {
  shades[2].linkedRemotes[0].address = 0x2002;
  TEST_ASSERT_EQUAL_HEX32(0x80000005, hearing(0x2002));
}
static void test_empty_slots_hear_nothing() {
  // What a deleted shade or group left behind.
  shades[4].address = 0x1005;
  groups[0].address = 0x2001;
  groups[0].linkedShades[0] = 1;
  TEST_ASSERT_EQUAL_HEX32(0, hearing(0x1005));
  TEST_ASSERT_EQUAL_HEX32(0, hearing(0x2001));
}
static void test_an_unknown_address_is_heard_by_nobody() {
  TEST_ASSERT_EQUAL_HEX32(0, hearing(0x9999));
  // And 0, which every free slot for a linked remote has.
  TEST_ASSERT_EQUAL_HEX32(0, hearing(0));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_shade_hears_its_own_remote);
  RUN_TEST(test_a_shade_hears_its_linked_remotes);
  RUN_TEST(test_a_group_is_heard_by_its_shades);
  RUN_TEST(test_a_group_with_a_shade_that_is_gone);
  RUN_TEST(test_a_linked_remote_with_a_groups_address);
  RUN_TEST(test_empty_slots_hear_nothing);
  RUN_TEST(test_an_unknown_address_is_heard_by_nobody);
  return UNITY_END();
}
