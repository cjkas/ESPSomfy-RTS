#include <unity.h>
#include <initializer_list>
#include "NetPolicy.h"

void setUp() {}
void tearDown() {}

using C = conn_types_t;

// preferredConn(configured, hasSsid, hasEthernet, linkUp, ethStarted, ethFailed)

/*********************************************************************
 * preferredConn: WiFi and the soft AP
 ********************************************************************/
static void test_wifi_with_an_ssid_uses_wifi() {
  TEST_ASSERT_TRUE(preferredConn(C::wifi, true, false, false, false, false) == C::wifi);
}
static void test_wifi_without_an_ssid_uses_the_soft_ap() {
  TEST_ASSERT_TRUE(preferredConn(C::wifi, false, true, false, false, false) == C::ap);
}
static void test_unset_and_ap_use_the_soft_ap() {
  TEST_ASSERT_TRUE(preferredConn(C::unset, true, true, true, true, false) == C::ap);
  TEST_ASSERT_TRUE(preferredConn(C::ap, true, true, true, true, false) == C::ap);
}

/*********************************************************************
 * preferredConn: ethernetpref
 ********************************************************************/
static void test_ethernetpref_tries_ethernet_first() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, true, true, false, false, false) == C::ethernet);
}
static void test_ethernetpref_with_a_link_uses_ethernet() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, true, true, true, true, false) == C::ethernet);
}
static void test_ethernetpref_without_a_link_falls_back_to_wifi() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, true, true, false, true, false) == C::wifi);
}
static void test_ethernetpref_falls_back_to_wifi_when_eth_begin_failed() {
  // ETH.begin isn't retried: each call leaks memory.
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, true, true, false, false, true) == C::wifi);
}
static void test_ethernetpref_without_ssid_or_link_uses_the_soft_ap() {
  // It used to stay on ethernet and never open the soft AP.
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, false, true, false, true, false) == C::ap);
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, false, true, false, false, true) == C::ap);
}
static void test_ethernetpref_on_a_chip_without_ethernet_uses_wifi() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, true, false, false, false, false) == C::wifi);
  TEST_ASSERT_TRUE(preferredConn(C::ethernetpref, false, false, false, false, false) == C::ap);
}

/*********************************************************************
 * preferredConn: ethernet
 ********************************************************************/
static void test_ethernet_tries_ethernet_first() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernet, false, true, false, false, false) == C::ethernet);
}
static void test_ethernet_without_a_link_uses_the_soft_ap() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernet, true, true, false, true, false) == C::ap);
}
static void test_ethernet_uses_the_soft_ap_when_eth_begin_failed() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernet, true, true, false, false, true) == C::ap);
}
static void test_ethernet_on_a_chip_without_ethernet_uses_wifi() {
  TEST_ASSERT_TRUE(preferredConn(C::ethernet, true, false, false, false, false) == C::wifi);
}

/*********************************************************************
 * offlineCounts
 ********************************************************************/
static void test_offline_counts_for_wifi_and_ethernet() {
  TEST_ASSERT_TRUE(offlineCounts(C::wifi, false));
  TEST_ASSERT_TRUE(offlineCounts(C::ethernet, false));
}
static void test_offline_on_the_soft_ap_does_not_count() {
  // No network set, or Ethernet without a link: it recovers on its own.
  TEST_ASSERT_FALSE(offlineCounts(C::ap, false));
}
static void test_offline_counts_after_a_failed_eth_begin() {
  // An Ethernet-only device on the soft AP after ETH.begin failed: only a
  // restart tries it again (#148 review).
  TEST_ASSERT_TRUE(offlineCounts(preferredConn(C::ethernet, false, true, false, false, true), true));
  TEST_ASSERT_TRUE(offlineCounts(preferredConn(C::ethernetpref, false, true, false, false, true), true));
}

/*********************************************************************
 * PendingConnect
 ********************************************************************/
static void test_pending_starts_empty() {
  PendingConnect p;
  TEST_ASSERT_TRUE(p.take() == C::unset);
}
static void test_pending_is_taken_once() {
  PendingConnect p;
  p.post(C::wifi);
  TEST_ASSERT_TRUE(p.take() == C::wifi);
  TEST_ASSERT_TRUE(p.take() == C::unset);
}
static void test_pending_is_dropped_when_that_link_goes_down_first() {
  PendingConnect p;
  p.post(C::wifi);
  p.cancel(C::wifi);
  TEST_ASSERT_TRUE(p.take() == C::unset);
}
static void test_pending_is_kept_when_the_other_link_goes_down() {
  PendingConnect p;
  p.post(C::ethernet);
  p.cancel(C::wifi);
  TEST_ASSERT_TRUE(p.take() == C::ethernet);
}

/*********************************************************************
 * LinkWatch
 ********************************************************************/
static void test_a_lost_connection_is_noticed_once() {
  for(C type : {C::wifi, C::ethernet}) {
    LinkWatch w;
    TEST_ASSERT_TRUE(w.lost(type, 1000) == C::unset);
    TEST_ASSERT_TRUE(w.lost(type, 2000) == C::unset);
    TEST_ASSERT_TRUE(w.lost(C::unset, 3000) == type);
    TEST_ASSERT_TRUE(w.lost(C::unset, 4000) == C::unset);
    w.lost(type, 5000);
    TEST_ASSERT_TRUE(w.lost(C::unset, 6000) == type);
  }
}
static void test_never_connected_loses_nothing() {
  LinkWatch w;
  TEST_ASSERT_TRUE(w.lost(C::unset, 1000) == C::unset);
  TEST_ASSERT_TRUE(w.lost(C::unset, 100000) == C::unset);
}
static void test_wifi_standing_in_for_ethernet_is_a_loss_but_not_the_other_way() {
  LinkWatch w;
  w.lost(C::wifi, 1000);
  TEST_ASSERT_TRUE(w.lost(C::ethernet, 2000) == C::unset);
  TEST_ASSERT_TRUE(w.lost(C::wifi, 3000) == C::ethernet);
}
static void test_moving_to_another_ap_loses_nothing() {
  LinkWatch w;
  w.lost(C::wifi, 1000);
  w.expectDrop(1000);
  TEST_ASSERT_TRUE(w.lost(C::unset, 1001) == C::unset);
  TEST_ASSERT_TRUE(w.lost(C::wifi, 5000) == C::unset);
}
static void test_a_move_to_another_ap_that_fails_is_a_loss() {
  LinkWatch w;
  w.lost(C::wifi, 1000);
  w.expectDrop(1000);
  TEST_ASSERT_TRUE(w.lost(C::unset, 1000 + LINK_DROP_GRACE_MS - 1) == C::unset);
  TEST_ASSERT_TRUE(w.lost(C::unset, 1000 + LINK_DROP_GRACE_MS) == C::wifi);
  TEST_ASSERT_TRUE(w.lost(C::unset, 1001 + LINK_DROP_GRACE_MS) == C::unset);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_wifi_with_an_ssid_uses_wifi);
  RUN_TEST(test_wifi_without_an_ssid_uses_the_soft_ap);
  RUN_TEST(test_unset_and_ap_use_the_soft_ap);
  RUN_TEST(test_ethernetpref_tries_ethernet_first);
  RUN_TEST(test_ethernetpref_with_a_link_uses_ethernet);
  RUN_TEST(test_ethernetpref_without_a_link_falls_back_to_wifi);
  RUN_TEST(test_ethernetpref_falls_back_to_wifi_when_eth_begin_failed);
  RUN_TEST(test_ethernetpref_without_ssid_or_link_uses_the_soft_ap);
  RUN_TEST(test_ethernetpref_on_a_chip_without_ethernet_uses_wifi);
  RUN_TEST(test_ethernet_tries_ethernet_first);
  RUN_TEST(test_ethernet_without_a_link_uses_the_soft_ap);
  RUN_TEST(test_ethernet_uses_the_soft_ap_when_eth_begin_failed);
  RUN_TEST(test_ethernet_on_a_chip_without_ethernet_uses_wifi);
  RUN_TEST(test_offline_counts_for_wifi_and_ethernet);
  RUN_TEST(test_offline_on_the_soft_ap_does_not_count);
  RUN_TEST(test_offline_counts_after_a_failed_eth_begin);
  RUN_TEST(test_pending_starts_empty);
  RUN_TEST(test_pending_is_taken_once);
  RUN_TEST(test_pending_is_dropped_when_that_link_goes_down_first);
  RUN_TEST(test_pending_is_kept_when_the_other_link_goes_down);
  RUN_TEST(test_a_lost_connection_is_noticed_once);
  RUN_TEST(test_never_connected_loses_nothing);
  RUN_TEST(test_wifi_standing_in_for_ethernet_is_a_loss_but_not_the_other_way);
  RUN_TEST(test_moving_to_another_ap_loses_nothing);
  RUN_TEST(test_a_move_to_another_ap_that_fails_is_a_loss);
  return UNITY_END();
}
