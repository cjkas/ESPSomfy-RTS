#include <unity.h>
#include <string>
#include <vector>
#include "DeviceHealth.h"
#include "ShadeBehaviour.h"

// What people see of the device's health: the radio's state and the last issue.

void setUp() {}
void tearDown() {}

static void test_any_fault_makes_an_enabled_radio_not_healthy() {
  TEST_ASSERT_EQUAL_STRING("healthy", radioHealthText(true, radio_fault_t::none));
  for(uint8_t f = 1; f <= static_cast<uint8_t>(radio_fault_t::hung); f++) {
    TEST_ASSERT_EQUAL_STRING("not healthy", radioHealthText(true, static_cast<radio_fault_t>(f)));
    TEST_ASSERT_EQUAL_STRING("disabled", radioHealthText(false, static_cast<radio_fault_t>(f)));
  }
  TEST_ASSERT_EQUAL_STRING("disabled", radioHealthText(false, radio_fault_t::none));
}
using R = issue_receiver_t;
static bool report(IssueBuffer &b, const char *text, uint32_t nowS) { return b.report(issue_severity_t::error, text, nowS); }
// Sends the receiver what waits for it.
static std::vector<std::string> take(IssueBuffer &b, R receiver) {
  std::vector<std::string> texts;
  while(const issue_t *issue = b.waiting(receiver)) {
    texts.push_back(issue->text);
    b.sent(receiver, issue->number);
  }
  return texts;
}
static void assertTaken(IssueBuffer &b, R receiver, std::vector<std::string> expected) { TEST_ASSERT_TRUE(take(b, receiver) == expected); }

static void test_there_is_no_issue_at_first() {
  IssueBuffer b;
  TEST_ASSERT_EQUAL_STRING("", b.last().text);
  TEST_ASSERT_EQUAL_STRING("", issueSeverityText(b.last().severity));
  TEST_ASSERT_FALSE(report(b, "", 1));
  TEST_ASSERT_FALSE(report(b, nullptr, 1));
  b.clockIs(1800000000, 5);
  TEST_ASSERT_EQUAL_UINT32(0, b.last().epoch);
  assertTaken(b, R::sockets, {});
  assertTaken(b, R::mqtt, {});
}
static void test_a_new_issue_replaces_the_last() {
  IssueBuffer b;
  TEST_ASSERT_TRUE(report(b, "one", 10));
  TEST_ASSERT_TRUE(report(b, "two", 20));
  TEST_ASSERT_EQUAL_STRING("two", b.last().text);
  TEST_ASSERT_EQUAL_UINT32(20, b.last().at);
}
// Clients hear about it once, and see since when it goes on.
static void test_an_issue_that_keeps_coming_back_counts_once() {
  IssueBuffer b;
  report(b, "one", 10);
  uint32_t now = 10;
  for(int i = 0; i < 5; i++) {
    now += ISSUE_REPEAT_S - 1;
    TEST_ASSERT_FALSE(report(b, "one", now));
  }
  TEST_ASSERT_EQUAL_UINT32(10, b.last().at);
  assertTaken(b, R::mqtt, {"one"});
}
static void test_the_same_issue_after_a_while_is_new() {
  IssueBuffer b;
  report(b, "one", 10);
  TEST_ASSERT_TRUE(report(b, "one", 10 + ISSUE_REPEAT_S));
  TEST_ASSERT_EQUAL_UINT32(10 + ISSUE_REPEAT_S, b.last().at);
  assertTaken(b, R::mqtt, {"one", "one"});
}
static void test_an_issue_keeps_its_severity() {
  IssueBuffer b;
  b.report(issue_severity_t::warning, "one", 10);
  TEST_ASSERT_EQUAL_STRING("warning", issueSeverityText(b.last().severity));
  b.report(issue_severity_t::error, "two", 20);
  TEST_ASSERT_EQUAL_STRING("error", issueSeverityText(b.last().severity));
  TEST_ASSERT_EQUAL_STRING("warning", issueSeverityText(b.waiting(R::mqtt)->severity));
}
static void test_the_same_text_at_another_severity_is_new() {
  IssueBuffer b;
  b.report(issue_severity_t::warning, "one", 10);
  TEST_ASSERT_TRUE(b.report(issue_severity_t::error, "one", 11));
  TEST_ASSERT_EQUAL_STRING("error", issueSeverityText(b.last().severity));
}
static void test_a_text_too_long_is_cut_and_still_repeats() {
  IssueBuffer b;
  const std::string text(ISSUE_SIZE + 40, 'x');
  TEST_ASSERT_TRUE(report(b, text.c_str(), 1));
  TEST_ASSERT_EQUAL(ISSUE_SIZE - 1, std::string(b.last().text).size());
  TEST_ASSERT_FALSE(report(b, text.c_str(), 2));
}
// An open web page doesn't take an issue from MQTT.
static void test_each_receiver_gets_every_issue_once_in_order() {
  IssueBuffer b;
  report(b, "one", 10);
  report(b, "two", 10);
  assertTaken(b, R::sockets, {"one", "two"});
  assertTaken(b, R::sockets, {});
  report(b, "three", 11);
  assertTaken(b, R::mqtt, {"one", "two", "three"});
  assertTaken(b, R::sockets, {"three"});
  TEST_ASSERT_EQUAL_STRING("three", b.last().text);
}
static void test_an_issue_waits_until_it_is_sent() {
  IssueBuffer b;
  report(b, "one", 10);
  TEST_ASSERT_EQUAL_STRING("one", b.waiting(R::mqtt)->text);
  TEST_ASSERT_EQUAL_STRING("one", b.waiting(R::mqtt)->text);
}
static void test_the_oldest_are_lost_when_too_many_wait() {
  IssueBuffer b;
  report(b, "0", 1);
  take(b, R::sockets);
  for(int i = 1; i <= ISSUE_BUFFER + 2; i++) report(b, std::to_string(i).c_str(), 1);
  assertTaken(b, R::mqtt, {"3", "4", "5", "6", "7"});
  assertTaken(b, R::sockets, {"3", "4", "5", "6", "7"});
}
static void test_nothing_waits_for_a_receiver_that_is_off() {
  IssueBuffer b;
  report(b, "one", 1);
  b.skip(R::mqtt);
  assertTaken(b, R::mqtt, {});
  report(b, "two", 2);
  assertTaken(b, R::mqtt, {"two"});
  assertTaken(b, R::sockets, {"one", "two"});
}
// NTP answers a while after the boot, and the restart is the first issue.
static void test_issues_from_before_the_clock_was_set_get_their_time() {
  IssueBuffer b;
  report(b, "one", 2);
  report(b, "two", 7);
  TEST_ASSERT_EQUAL_UINT32(0, b.last().epoch);
  b.clockIs(1800000010, 10);
  TEST_ASSERT_EQUAL_UINT32(1800000002, b.waiting(R::mqtt)->epoch);
  TEST_ASSERT_EQUAL_UINT32(1800000007, b.last().epoch);
  // It stays as it is, so that clients don't see it change.
  b.clockIs(1800000025, 20);
  TEST_ASSERT_EQUAL_UINT32(1800000007, b.last().epoch);
}
static void test_a_reused_slot_gets_its_own_time() {
  IssueBuffer b;
  for(int i = 0; i <= ISSUE_BUFFER; i++) {
    report(b, std::to_string(i).c_str(), i);
    b.clockIs(1800000000 + i, i);
    TEST_ASSERT_EQUAL_UINT32(1800000000 + i, b.last().epoch);
  }
}
static void test_a_shade_issue_gives_the_reason_there_is() {
  char buff[ISSUE_SIZE];
  shadeIssueText(buff, sizeof(buff), "Kitchen", ISSUE_NOT_SENT, "The radio is paused");
  TEST_ASSERT_EQUAL_STRING("Kitchen: command not sent. The radio is paused", buff);
  shadeIssueText(buff, sizeof(buff), "Kitchen", ISSUE_STOP, nullptr);
  TEST_ASSERT_EQUAL_STRING("Kitchen: stop not sent, it runs on to its limit", buff);
}
// Nothing is cut off: 20 characters is the longest name.
static void test_every_shade_issue_fits() {
  const std::string name(20, 'N');
  for(const char *what : {ISSUE_NOT_SENT, ISSUE_CUT_SHORT, ISSUE_STOP, ISSUE_FAVORITE})
    for(uint8_t f = 1; f <= static_cast<uint8_t>(radio_fault_t::hung); f++)
      for(bool integrated : {false, true}) {
        const std::string why = radioFaultText(static_cast<radio_fault_t>(f), integrated);
        char buff[ISSUE_SIZE];
        shadeIssueText(buff, sizeof(buff), name.c_str(), what, why.c_str());
        TEST_ASSERT_EQUAL_STRING((name + ": " + what + ". " + why).c_str(), buff);
      }
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_any_fault_makes_an_enabled_radio_not_healthy);
  RUN_TEST(test_there_is_no_issue_at_first);
  RUN_TEST(test_a_new_issue_replaces_the_last);
  RUN_TEST(test_an_issue_that_keeps_coming_back_counts_once);
  RUN_TEST(test_the_same_issue_after_a_while_is_new);
  RUN_TEST(test_an_issue_keeps_its_severity);
  RUN_TEST(test_the_same_text_at_another_severity_is_new);
  RUN_TEST(test_a_text_too_long_is_cut_and_still_repeats);
  RUN_TEST(test_each_receiver_gets_every_issue_once_in_order);
  RUN_TEST(test_an_issue_waits_until_it_is_sent);
  RUN_TEST(test_the_oldest_are_lost_when_too_many_wait);
  RUN_TEST(test_nothing_waits_for_a_receiver_that_is_off);
  RUN_TEST(test_issues_from_before_the_clock_was_set_get_their_time);
  RUN_TEST(test_a_reused_slot_gets_its_own_time);
  RUN_TEST(test_a_shade_issue_gives_the_reason_there_is);
  RUN_TEST(test_every_shade_issue_fits);
  return UNITY_END();
}
