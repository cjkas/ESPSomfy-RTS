#include <initializer_list>
#include <unity.h>
#include "SsdpQueue.h"

void setUp() {}
void tearDown() {}

static const uint32_t CLIENT = 0x0A00000A;
static const char *ROOT = "upnp:rootdevice";
using R = response_types_t;
using Q = ssdp_queued_t;

// Fills every slot with replies due at sendTime, each to its own port.
static void fill(SsdpQueue &queue, uint32_t sendTime) {
  for(uint16_t i = 0; i < SSDP_QUEUE_SIZE; i++)
    TEST_ASSERT_TRUE(queue.add(CLIENT, 1000 + i, nullptr, ROOT, R::root, sendTime) == Q::added);
}

/*********************************************************************
 * add and takeDue
 ********************************************************************/
static void test_a_reply_comes_back_as_it_was_queued() {
  SsdpQueue queue;
  ssdp_response_t r;
  UPNPDeviceType *dev = reinterpret_cast<UPNPDeviceType *>(&queue);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, dev, "uuid:1234", R::uuid, 500) == Q::added);
  TEST_ASSERT_TRUE(queue.takeDue(500, r));
  TEST_ASSERT_EQUAL_UINT32(CLIENT, r.address);
  TEST_ASSERT_EQUAL_UINT16(1900, r.port);
  TEST_ASSERT_TRUE(r.dev == dev);
  TEST_ASSERT_EQUAL_STRING("uuid:1234", r.st);
  TEST_ASSERT_TRUE(r.responseType == R::uuid);
}
static void test_a_reply_is_taken_once_and_not_before_it_is_due() {
  SsdpQueue queue;
  ssdp_response_t r;
  TEST_ASSERT_FALSE(queue.takeDue(0, r));
  queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 500);
  TEST_ASSERT_FALSE(queue.takeDue(499, r));
  TEST_ASSERT_TRUE(queue.takeDue(500, r));
  TEST_ASSERT_FALSE(queue.takeDue(500, r));
}
static void test_a_long_st_is_cut_to_fit() {
  SsdpQueue queue;
  ssdp_response_t r;
  char st[SSDP_DEVICE_TYPE_SIZE + 20];
  memset(st, 'x', sizeof(st) - 1);
  st[sizeof(st) - 1] = '\0';
  queue.add(CLIENT, 1900, nullptr, st, R::deviceType, 0);
  // It still matches the search it came from.
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, st, R::deviceType, 0) == Q::merged);
  TEST_ASSERT_TRUE(queue.takeDue(0, r));
  TEST_ASSERT_EQUAL_UINT32(SSDP_DEVICE_TYPE_SIZE - 1, strlen(r.st));
}

/*********************************************************************
 * Due order
 ********************************************************************/
static void test_the_longest_due_reply_goes_first() {
  SsdpQueue queue;
  ssdp_response_t r;
  queue.add(CLIENT, 1, nullptr, ROOT, R::root, 300);
  queue.add(CLIENT, 2, nullptr, ROOT, R::root, 100);
  queue.add(CLIENT, 3, nullptr, ROOT, R::root, 200);
  queue.add(CLIENT, 4, nullptr, ROOT, R::root, 9000);
  for(uint16_t port : { 2, 3, 1 }) {
    TEST_ASSERT_TRUE(queue.takeDue(1000, r));
    TEST_ASSERT_EQUAL_UINT16(port, r.port);
  }
  TEST_ASSERT_FALSE(queue.takeDue(1000, r));
}
static void test_due_order_across_millis_wrapping() {
  SsdpQueue queue;
  ssdp_response_t r;
  queue.add(CLIENT, 1, nullptr, ROOT, R::root, 5);
  queue.add(CLIENT, 2, nullptr, ROOT, R::root, 0xFFFFFFF0u);
  TEST_ASSERT_FALSE(queue.takeDue(0xFFFFFF00u, r));
  TEST_ASSERT_TRUE(queue.takeDue(10, r));
  TEST_ASSERT_EQUAL_UINT16(2, r.port);
  TEST_ASSERT_TRUE(queue.takeDue(10, r));
  TEST_ASSERT_EQUAL_UINT16(1, r.port);
}

/*********************************************************************
 * Merging
 ********************************************************************/
static void test_a_repeated_search_is_merged_at_the_earlier_time() {
  SsdpQueue queue;
  ssdp_response_t r;
  queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 5000);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 1000) == Q::merged);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 9000) == Q::merged);
  TEST_ASSERT_TRUE(queue.takeDue(1000, r));
  TEST_ASSERT_FALSE(queue.takeDue(9000, r));
}
static void test_only_the_same_search_from_the_same_client_is_merged() {
  SsdpQueue queue;
  queue.add(CLIENT, 1900, nullptr, "ssdp:all", R::root, 0);
  TEST_ASSERT_TRUE(queue.add(CLIENT + 1, 1900, nullptr, "ssdp:all", R::root, 0) == Q::added);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1901, nullptr, "ssdp:all", R::root, 0) == Q::added);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, "ssdp:all", R::uuid, 0) == Q::added);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 0) == Q::added);
}
static void test_a_sent_reply_does_not_take_a_new_search() {
  SsdpQueue queue;
  ssdp_response_t r;
  queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 0);
  TEST_ASSERT_TRUE(queue.takeDue(0, r));
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1900, nullptr, ROOT, R::root, 0) == Q::added);
}

/*********************************************************************
 * A full queue
 ********************************************************************/
static void test_a_full_queue_drops_and_counts() {
  SsdpQueue queue;
  fill(queue, 100);
  TEST_ASSERT_EQUAL_UINT16(0, queue.takeDropped());
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1, nullptr, ROOT, R::root, 0) == Q::dropped);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 2, nullptr, ROOT, R::root, 0) == Q::dropped);
  TEST_ASSERT_EQUAL_UINT16(2, queue.takeDropped());
  TEST_ASSERT_EQUAL_UINT16(0, queue.takeDropped());
}
static void test_a_full_queue_still_merges() {
  SsdpQueue queue;
  fill(queue, 100);
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1000 + SSDP_QUEUE_SIZE - 1, nullptr, ROOT, R::root, 50) == Q::merged);
  TEST_ASSERT_EQUAL_UINT16(0, queue.takeDropped());
}
static void test_sending_a_reply_frees_its_slot() {
  SsdpQueue queue;
  ssdp_response_t r;
  fill(queue, 100);
  TEST_ASSERT_TRUE(queue.takeDue(100, r));
  TEST_ASSERT_TRUE(queue.add(CLIENT, 1, nullptr, ROOT, R::root, 100) == Q::added);
}

/*********************************************************************
 * reset
 ********************************************************************/
static void test_reset_forgets_the_replies_and_the_drops() {
  SsdpQueue queue;
  ssdp_response_t r;
  fill(queue, 0);
  queue.add(CLIENT, 1, nullptr, ROOT, R::root, 0);
  queue.reset();
  TEST_ASSERT_FALSE(queue.takeDue(1000, r));
  TEST_ASSERT_EQUAL_UINT16(0, queue.takeDropped());
  fill(queue, 0);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_reply_comes_back_as_it_was_queued);
  RUN_TEST(test_a_reply_is_taken_once_and_not_before_it_is_due);
  RUN_TEST(test_a_long_st_is_cut_to_fit);
  RUN_TEST(test_the_longest_due_reply_goes_first);
  RUN_TEST(test_due_order_across_millis_wrapping);
  RUN_TEST(test_a_repeated_search_is_merged_at_the_earlier_time);
  RUN_TEST(test_only_the_same_search_from_the_same_client_is_merged);
  RUN_TEST(test_a_sent_reply_does_not_take_a_new_search);
  RUN_TEST(test_a_full_queue_drops_and_counts);
  RUN_TEST(test_a_full_queue_still_merges);
  RUN_TEST(test_sending_a_reply_frees_its_slot);
  RUN_TEST(test_reset_forgets_the_replies_and_the_drops);
  return UNITY_END();
}
