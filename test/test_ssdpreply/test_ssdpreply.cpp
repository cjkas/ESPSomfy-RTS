#include <unity.h>
#include "SsdpReply.h"

void setUp() {}
void tearDown() {}

static const char *UUID = "38323636-4558-4dda-9188-cda0e6000000";
static const char *TYPE = "urn:schemas-rstrouse-org:device:ESPSomfyRTS:1";

/*********************************************************************
 * ssdpSearchKind
 ********************************************************************/
static void test_search_kinds() {
  TEST_ASSERT_TRUE(ssdpSearchKind("ssdp:all") == ssdp_search_t::all);
  TEST_ASSERT_TRUE(ssdpSearchKind("upnp:rootdevice") == ssdp_search_t::root);
  TEST_ASSERT_TRUE(ssdpSearchKind("uuid:38323636-4558") == ssdp_search_t::uuid);
  TEST_ASSERT_TRUE(ssdpSearchKind(TYPE) == ssdp_search_t::urn);
}
static void test_other_targets_get_no_reply() {
  TEST_ASSERT_TRUE(ssdpSearchKind("") == ssdp_search_t::none);
  TEST_ASSERT_TRUE(ssdpSearchKind("ssdp:alive") == ssdp_search_t::none);
  TEST_ASSERT_TRUE(ssdpSearchKind("upnp:rootdevice2") == ssdp_search_t::none);
}

/*********************************************************************
 * ssdpParseMx
 ********************************************************************/
static void test_mx_is_read_as_seconds() {
  TEST_ASSERT_EQUAL_UINT8(3, ssdpParseMx("3"));
  TEST_ASSERT_EQUAL_UINT8(255, ssdpParseMx("255"));
}
static void test_a_huge_mx_does_not_wrap() {
  TEST_ASSERT_EQUAL_UINT8(255, ssdpParseMx("256"));
  TEST_ASSERT_EQUAL_UINT8(255, ssdpParseMx("257"));
  TEST_ASSERT_EQUAL_UINT8(255, ssdpParseMx("99999999999999999999"));
  TEST_ASSERT_EQUAL_UINT8(5, ssdpReplyWait(true, ssdpParseMx("257")));
}
static void test_an_mx_that_is_not_positive_is_0() {
  TEST_ASSERT_EQUAL_UINT8(0, ssdpParseMx("0"));
  TEST_ASSERT_EQUAL_UINT8(0, ssdpParseMx("-1"));
  TEST_ASSERT_EQUAL_UINT8(0, ssdpParseMx(""));
  TEST_ASSERT_EQUAL_UINT8(0, ssdpParseMx("soon"));
}

/*********************************************************************
 * ssdpReplyWait
 ********************************************************************/
static void test_a_unicast_search_is_answered_at_once() {
  // Even with an MX: unicast searches don't carry one that applies.
  TEST_ASSERT_EQUAL_UINT8(0, ssdpReplyWait(false, 0));
  TEST_ASSERT_EQUAL_UINT8(0, ssdpReplyWait(false, 3));
}
static void test_a_multicast_search_waits_within_its_mx() {
  TEST_ASSERT_EQUAL_UINT8(1, ssdpReplyWait(true, 1));
  TEST_ASSERT_EQUAL_UINT8(5, ssdpReplyWait(true, 5));
}
static void test_a_large_mx_is_capped_at_5_seconds() {
  TEST_ASSERT_EQUAL_UINT8(5, ssdpReplyWait(true, 120));
  TEST_ASSERT_EQUAL_UINT8(5, ssdpReplyWait(true, 255));
}

/*********************************************************************
 * ssdpSearchUuid
 ********************************************************************/
static void test_a_uuid_search_drops_the_prefix() {
  TEST_ASSERT_EQUAL_STRING(UUID, ssdpSearchUuid("uuid:38323636-4558-4dda-9188-cda0e6000000"));
}
static void test_a_bare_uuid_is_left_alone() {
  TEST_ASSERT_EQUAL_STRING(UUID, ssdpSearchUuid(UUID));
}

/*********************************************************************
 * ssdpReplySt
 ********************************************************************/
static void test_each_ssdp_all_reply_carries_its_own_st() {
  char buf[64];
  TEST_ASSERT_EQUAL_STRING("upnp:rootdevice", ssdpReplySt("ssdp:all", response_types_t::root, UUID, TYPE, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("uuid:38323636-4558-4dda-9188-cda0e6000000",
    ssdpReplySt("ssdp:all", response_types_t::uuid, UUID, TYPE, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING(TYPE, ssdpReplySt("ssdp:all", response_types_t::deviceType, UUID, TYPE, buf, sizeof(buf)));
}
static void test_other_searches_are_answered_with_their_own_st() {
  char buf[64];
  TEST_ASSERT_EQUAL_STRING("upnp:rootdevice", ssdpReplySt("upnp:rootdevice", response_types_t::root, UUID, TYPE, buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING(TYPE, ssdpReplySt(TYPE, response_types_t::deviceType, UUID, TYPE, buf, sizeof(buf)));
}
static void test_a_short_buffer_truncates_the_uuid_st() {
  char buf[8];
  TEST_ASSERT_EQUAL_STRING("uuid:38", ssdpReplySt("ssdp:all", response_types_t::uuid, UUID, TYPE, buf, sizeof(buf)));
}

/*********************************************************************
 * ssdpReplyDue
 ********************************************************************/
static void test_a_reply_is_due_from_its_send_time() {
  TEST_ASSERT_FALSE(ssdpReplyDue(999, 1000));
  TEST_ASSERT_TRUE(ssdpReplyDue(1000, 1000));
  TEST_ASSERT_TRUE(ssdpReplyDue(1001, 1000));
}
static void test_a_reply_is_due_across_millis_wrapping() {
  // Queued 2 s before millis() wraps, for 1 s after it.
  const uint32_t sendTime = 1000;
  TEST_ASSERT_FALSE(ssdpReplyDue(0xFFFFFFFFu - 2000, sendTime));
  TEST_ASSERT_TRUE(ssdpReplyDue(1500, sendTime));
}

static void test_unicast_advances_a_pending_multicast_reply() {
  const uint32_t now = 1000;
  const uint32_t deadline = ssdpEarlierDeadline(now + 4000, now);
  TEST_ASSERT_TRUE(ssdpReplyDue(now, deadline));
}
static void test_retries_keep_the_earliest_deadline() {
  TEST_ASSERT_EQUAL_UINT32(1500, ssdpEarlierDeadline(5000, 1500));
  TEST_ASSERT_EQUAL_UINT32(1500, ssdpEarlierDeadline(1500, 5000));
}
static void test_duplicate_deadlines_across_millis_wrap() {
  const uint32_t before = 0xFFFFFFF0u;
  TEST_ASSERT_EQUAL_UINT32(before, ssdpEarlierDeadline(100, before));
  TEST_ASSERT_EQUAL_UINT32(before, ssdpEarlierDeadline(before, 100));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_search_kinds);
  RUN_TEST(test_other_targets_get_no_reply);
  RUN_TEST(test_mx_is_read_as_seconds);
  RUN_TEST(test_a_huge_mx_does_not_wrap);
  RUN_TEST(test_an_mx_that_is_not_positive_is_0);
  RUN_TEST(test_a_unicast_search_is_answered_at_once);
  RUN_TEST(test_a_multicast_search_waits_within_its_mx);
  RUN_TEST(test_a_large_mx_is_capped_at_5_seconds);
  RUN_TEST(test_a_uuid_search_drops_the_prefix);
  RUN_TEST(test_a_bare_uuid_is_left_alone);
  RUN_TEST(test_each_ssdp_all_reply_carries_its_own_st);
  RUN_TEST(test_other_searches_are_answered_with_their_own_st);
  RUN_TEST(test_a_short_buffer_truncates_the_uuid_st);
  RUN_TEST(test_a_reply_is_due_from_its_send_time);
  RUN_TEST(test_a_reply_is_due_across_millis_wrapping);
  RUN_TEST(test_unicast_advances_a_pending_multicast_reply);
  RUN_TEST(test_retries_keep_the_earliest_deadline);
  RUN_TEST(test_duplicate_deadlines_across_millis_wrap);
  return UNITY_END();
}
