#include <unity.h>
#include <vector>
#include "esp_log.h"
#include "ShadeBehaviour.h"

// Scenario tests pinning what ShadeBehaviour does today, moved unchanged from
// SomfyShade.  Where the copies of a rule disagree the test says "today:" so
// a later reconcile shows up as a test change (the one left is #85).

#define ASSERT_POS(expected, actual) TEST_ASSERT_FLOAT_WITHIN(0.5f, (expected), (actual))
#define ASSERT_CMD(expected, actual) TEST_ASSERT_EQUAL_HEX8(static_cast<uint8_t>(expected), static_cast<uint8_t>(actual))

static const uint32_t ADDRESS = 0x123456;
static const uint32_t REMOTE = 0x654321;

// One command the shade sent through its MotorLink.
struct Sent {
  somfy_commands cmd;  // As it went on air, after flipCommands.
  uint8_t repeat;
  uint8_t stepSize;
  uint16_t delayMs;
  bool priority;
  uint32_t ticket;
  uint16_t stopWaitMs;
};
// Builds the frame the way SomfyRemote::sendCommandAfter does and hands out
// tickets 1, 2, 3, ...  gpio sends without a ticket, refuseNext makes the
// radio refuse the next command.
struct FakeLink : MotorLink {
  somfy_frame_t &lastFrame;
  const RemoteSettings &remote;
  std::vector<Sent> sent;
  uint16_t rollingCode = 100;
  uint32_t nextTicket = 1;
  bool refuseNext = false;
  const char *refuseWhy = nullptr;
  uint32_t refuseFrom = 0;  // Refuses from this ticket on, 0 for never.
  bool gpio = false;
  FakeLink(somfy_frame_t &lastFrame, const RemoteSettings &remote) : lastFrame(lastFrame), remote(remote) {}
  send_result_t send(somfy_commands cmd, uint8_t repeat, uint8_t stepSize, uint16_t delayMs, bool priority, uint16_t stopWaitMs) override {
    send_result_t result;
    if(this->refuseFrom != 0 && this->nextTicket >= this->refuseFrom) return result;
    if(this->refuseNext) {
      this->refuseNext = false;
      result.why = this->refuseWhy;
      if(this->refuseWhy) result.severity = issue_severity_t::error;
      return result;
    }
    somfy_frame_t frame = this->lastFrame;
    frame.rollingCode = this->rollingCode + 1;
    frame.remoteAddress = ADDRESS;
    frame.cmd = this->remote.flipCommands ? flipCommand(cmd) : cmd;
    frame.repeats = repeat;
    frame.bitLength = this->remote.bitLength;
    frame.stepSize = stepSize;
    frame.valid = true;
    frame.encKey = 0xA0 | static_cast<uint8_t>(frame.rollingCode & 0x000F);
    frame.processed = false;
    if(!this->gpio) {
      somfy_tx_job_t job;
      encodeTxJob(job, frame, repeat);
      result.ticket = this->nextTicket++;
    }
    result.sent = true;
    this->rollingCode = frame.rollingCode;
    this->lastFrame = frame;
    this->sent.push_back({frame.cmd, repeat, stepSize, delayMs, priority, result.ticket, stopWaitMs});
    return result;
  }
};
struct Command {
  somfy_commands cmd;
  std::string source;
};
struct FakeEvents : ShadeEvents {
  uint16_t changed = 0;
  std::vector<Command> commands;
  int saves = 0;
  int sensorFlags = 0;
  std::vector<std::string> issues;
  void onChanged(uint16_t bits) override { this->changed |= bits; }
  void onCommand(somfy_commands cmd, const char *source, uint32_t) override { this->commands.push_back({cmd, source}); }
  void onSaveWanted() override { this->saves++; }
  void onSensorFlags() override { this->sensorFlags++; }
  send_result_t cause;  // Of the last issue.
  void onIssue(const char *what, const send_result_t &cause) override {
    this->issues.push_back(what);
    this->cause = cause;
  }
};

// A shade with its settings, link and events, and a clock.
struct Rig {
  ShadeSettings settings;
  RemoteSettings remote;
  somfy_frame_t lastFrame;
  FakeLink link{lastFrame, remote};
  FakeEvents events;
  uint8_t id = 1;
  char name[21] = "Test";
  ShadeBehaviour b{settings, remote, lastFrame, link, events, id, name};
  uint32_t now = 1000;
  uint16_t remoteCode = 500;
  Rig() {
    this->remote.bitLength = 56;
    this->lastFrame.remoteAddress = ADDRESS;
  }
  const ShadeBehaviour::State &st() const { return this->b.state(); }
  // loop() passes for ms, 10 ms apart.
  void run(uint32_t ms) {
    for(uint32_t t = 0; t < ms; t += 10) {
      this->now += 10;
      this->b.tick(this->now);
    }
  }
  // Whether the shade reported what it did.
  bool event(tx_event_t type, uint32_t ticket) {
    somfy_tx_event_t evt;
    evt.type = type;
    evt.ticket = ticket;
    evt.at = this->now;
    return this->b.onTxEvent(evt);
  }
  // The radio starts the last job sent.
  void onAir() { this->event(tx_event_t::started, this->lastSent().ticket); }
  const Sent &lastSent() const { return this->link.sent.back(); }
  // A remote press: the first frame, then repeats more of the same frame.
  void press(somfy_commands cmd, uint8_t repeats = 0, uint32_t address = ADDRESS, uint8_t stepSize = 0) {
    somfy_frame_t frame;
    frame.valid = true;
    frame.cmd = cmd;
    frame.stepSize = stepSize;
    frame.remoteAddress = address;
    frame.rollingCode = ++this->remoteCode;
    this->b.onFrame(frame, false, this->now);
    for(uint8_t i = 0; i < repeats; i++) {
      this->now += 30;
      this->b.onFrame(frame, false, this->now);
    }
  }
  // Receive passes with no frame, as loop() calls onWaitingFrame.
  void wait(uint32_t ms) {
    for(uint32_t t = 0; t < ms; t += 10) {
      this->now += 10;
      this->b.onWaitingFrame(this->now);
      this->b.tick(this->now);
    }
  }
  // A sensor sends each status several times in a row: frames is how many of
  // them are heard.
  void sensorFrame(bool sunny, bool windy, uint8_t frames = 2) {
    somfy_frame_t frame;
    frame.valid = true;
    frame.cmd = somfy_commands::Sensor;
    frame.remoteAddress = ADDRESS;
    // The sensor's bits ride in the rolling code, shifted down by four.
    frame.rollingCode = (sunny ? 0x02 : 0) | (windy ? 0x01 : 0);
    for(uint8_t i = 0; i < frames; i++) this->b.onFrame(frame, false, this->now);
  }
};

void setUp() {}
void tearDown() {}

/*********************************************************************
 * Commands from the web, MQTT and Home Assistant
 ********************************************************************/
static void test_down_waits_for_the_radio_then_travels() {
  Rig r;
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::Down, 1, 0, r.now));
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  ASSERT_POS(100, r.st().target);
  r.run(2000);
  // The motor hasn't started until the command is on air.
  ASSERT_POS(0, r.st().currentPos);
  TEST_ASSERT_EQUAL_INT8(1, r.st().direction);
  r.onAir();
  r.run(5000);
  ASSERT_POS(50, r.st().currentPos);
  r.run(5100);
  ASSERT_POS(100, r.st().currentPos);
  TEST_ASSERT_EQUAL_INT8(0, r.st().direction);
  TEST_ASSERT_TRUE(r.events.saves > 0);
  TEST_ASSERT_TRUE(r.events.changed & SHADE_CHANGED_POSITION);
  // A run to the end limit sends no stop.
  TEST_ASSERT_EQUAL(1, r.link.sent.size());
}
static void test_refused_command_moves_nothing() {
  Rig r;
  r.link.refuseNext = true;
  TEST_ASSERT_FALSE(r.b.sendCommand(somfy_commands::Down, 1, 0, r.now));
  ASSERT_POS(0, r.st().target);
  r.run(1000);
  TEST_ASSERT_EQUAL_INT8(0, r.st().direction);
  TEST_ASSERT_EQUAL(0, r.events.commands.size());
}
static void test_hold_times_out_without_a_radio_event() {
  Rig r;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.run(29000);
  ASSERT_POS(0, r.st().currentPos);
  r.run(2000);
  // After 30 s it moves anyway, timed from the end of the hold.
  TEST_ASSERT_TRUE(r.st().currentPos > 0);
}
static void test_gpio_command_moves_at_once() {
  Rig r;
  r.link.gpio = true;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.run(5000);
  ASSERT_POS(50, r.st().currentPos);
}
static void test_same_direction_again_stops_tracking() {
  Rig r;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.onAir();
  r.run(3000);
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::Down, 1, 0, r.now));
  // The motor stops by itself when it gets the same direction again.
  ASSERT_POS(r.st().currentPos, r.st().target);
  r.run(1000);
  ASSERT_POS(30, r.st().currentPos);
  TEST_ASSERT_EQUAL_INT8(0, r.st().direction);
}
static void test_stop_from_the_web_works_through_the_echo() {
  Rig r;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.onAir();
  r.run(4000);
  // sendCommand only sends Stop; hearing its own frame is what stops the shade.
  r.b.sendCommand(somfy_commands::Stop, 1, 0, r.now);
  ASSERT_CMD(somfy_commands::Stop, r.lastSent().cmd);
  ASSERT_POS(40, r.st().target);
  ASSERT_CMD(somfy_commands::Stop, r.events.commands.back().cmd);
  TEST_ASSERT_EQUAL_STRING("internal", r.events.commands.back().source.c_str());
}
static void test_move_to_target_sends_a_stop_there() {
  Rig r;
  TEST_ASSERT_TRUE(r.b.moveToTarget(40, -1, r.now));
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  r.onAir();
  r.run(4100);
  ASSERT_POS(40, r.st().currentPos);
  TEST_ASSERT_EQUAL(2, r.link.sent.size());
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  TEST_ASSERT_TRUE(r.lastSent().priority);
  r.event(tx_event_t::finished, r.lastSent().ticket);
  r.run(1000);
  ASSERT_POS(40, r.st().currentPos);
}
static void test_dropped_stop_runs_on_to_the_limit() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(4100);
  r.event(tx_event_t::dropped, r.lastSent().ticket);
  ASSERT_POS(100, r.st().target);
  r.run(7000);
  ASSERT_POS(100, r.st().currentPos);
}
static void test_a_move_dropped_with_its_stop_leaves_the_shade_where_it_is() {
  // What a radio fault does to a Down and the My that should stop it.  The
  // motor never started, so the dropped stop must not run it on to the limit.
  Rig r;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  const uint32_t down = r.lastSent().ticket;
  r.run(200);
  r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
  TEST_ASSERT_EQUAL(2, r.link.sent.size());
  r.event(tx_event_t::dropped, down);
  r.event(tx_event_t::dropped, r.lastSent().ticket);
  r.run(2000);
  ASSERT_POS(0, r.st().currentPos);
  ASSERT_POS(0, r.st().target);
  TEST_ASSERT_TRUE(r.b.isIdle());
}
// A shade at 40% that a Down has running, as the radio sent it.
static void goDown(Rig &r) {
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.onAir();
  r.run(4000);
  ASSERT_POS(40, r.st().currentPos);
}
static void assertRunsDown(Rig &r, const char *what) {
  TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 100, r.st().target, what);
  r.run(6100);
  TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 100, r.st().currentPos, what);
  TEST_ASSERT_TRUE_MESSAGE(r.b.isIdle(), what);
}
static void test_a_dropped_stop_of_the_user_runs_on_to_the_limit() {
  // Each stops a shade that goes down: My, the same direction again, and the
  // Stop and Toggle of an 80-bit motor.
  for(somfy_commands cmd : {somfy_commands::My, somfy_commands::Down, somfy_commands::Stop, somfy_commands::Toggle}) {
    for(bool ticked : {false, true}) {
      Rig r;
      r.remote.bitLength = 80;
      goDown(r);
      TEST_ASSERT_TRUE(r.b.sendCommand(cmd, 1, 0, r.now));
      // The radio may drop it before the shade's next pass, or later.
      if(ticked) r.run(300);
      ASSERT_POS(40, r.st().target);
      r.event(tx_event_t::dropped, r.lastSent().ticket);
      assertRunsDown(r, translateSomfyCommand(cmd).c_str());
    }
  }
}
static void test_a_stop_of_the_user_that_went_out_stays() {
  Rig r;
  goDown(r);
  r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
  r.onAir();
  r.event(tx_event_t::aborted, r.lastSent().ticket);
  r.run(3000);
  ASSERT_POS(40, r.st().currentPos);
}
static void test_a_dropped_group_stop_runs_on_to_the_limit() {
  for(bool ticked : {false, true}) {
    Rig r;
    goDown(r);
    // As the group sends it: the job is queued, then each shade hears of it.
    r.b.onTxQueued(77, r.now);
    r.b.onGroupCommand(somfy_commands::My, 1, 77, r.now);
    if(ticked) r.run(300);
    ASSERT_POS(40, r.st().target);
    r.event(tx_event_t::dropped, 77);
    assertRunsDown(r, "group My");
  }
}
static void test_a_dropped_stop_of_a_tilt_runs_the_tilt_on() {
  Rig r;
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::tiltonly;
  r.settings.tiltTime = 2000;
  r.b.restore(100, 0, -1, -1);
  for(bool tiltCommand : {false, true}) {
    r.b.setPosition(-1, 0);
    r.b.sendTiltCommand(somfy_commands::Down, r.now);
    r.onAir();
    r.run(1000);
    ASSERT_POS(50, r.st().currentTiltPos);
    if(tiltCommand) r.b.sendTiltCommand(somfy_commands::My, r.now);
    else r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
    ASSERT_POS(50, r.st().tiltTarget);
    r.event(tx_event_t::dropped, r.lastSent().ticket);
    r.run(1100);
    ASSERT_POS(100, r.st().currentTiltPos);
    ASSERT_POS(100, r.st().currentPos);
  }
}
static void test_a_stop_over_gpio_has_nothing_to_drop() {
  Rig r;
  r.link.gpio = true;
  r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
  r.run(4000);
  r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
  r.event(tx_event_t::dropped, 0);
  r.run(3000);
  ASSERT_POS(40, r.st().currentPos);
}
static void test_a_dropped_stop_and_the_my_after_it() {
  // The second My finds the shade stopped and goes to the favorite.  The motor
  // got neither and is still going down.
  Rig r;
  r.b.restore(0, 0, 10, -1);
  goDown(r);
  r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
  const uint32_t stop = r.lastSent().ticket;
  r.run(100);
  r.b.sendCommand(somfy_commands::My, 1, 0, r.now);
  TEST_ASSERT_NOT_EQUAL(stop, r.lastSent().ticket);
  ASSERT_POS(10, r.st().target);
  r.run(100);
  r.event(tx_event_t::dropped, stop);
  r.event(tx_event_t::dropped, r.lastSent().ticket);
  assertRunsDown(r, "two Mys");
}
static void test_a_dropped_stop_with_the_tilt_move_after_it() {
  // An integrated tilt: the slats stay turned the way the lift runs on.
  Rig r;
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::integrated;
  r.settings.tiltTime = 2000;
  r.b.moveToTarget(40, 50, r.now);
  r.onAir();
  r.run(6100);
  TEST_ASSERT_EQUAL(3, r.link.sent.size());
  r.event(tx_event_t::dropped, r.link.sent[1].ticket);
  r.event(tx_event_t::dropped, r.link.sent[2].ticket);
  r.run(10000);
  ASSERT_POS(100, r.st().currentPos);
  ASSERT_POS(100, r.st().currentTiltPos);
  TEST_ASSERT_TRUE(r.b.isIdle());
  // And no My to the motor that has stopped there.
  TEST_ASSERT_EQUAL(3, r.link.sent.size());
}
static void test_a_dropped_stop_with_the_favorite_after_it() {
  // Both are dropped before the shade's next pass.
  Rig r;
  r.b.setMyPosition(40, -1, r.now);
  r.onAir();
  while(r.link.sent.size() < 3) r.run(10);
  r.event(tx_event_t::dropped, r.link.sent[1].ticket);
  r.event(tx_event_t::dropped, r.link.sent[2].ticket);
  assertRunsDown(r, "stop and favorite");
  TEST_ASSERT_EQUAL_FLOAT(-1, r.st().myPos);
}
static void test_a_refused_tilt_after_a_stop_is_not_simulated() {
  // A fault takes the stop but refuses the tilt that should follow.
  Rig r;
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::integrated;
  r.settings.tiltTime = 2000;
  r.b.moveToTarget(40, 50, r.now);
  r.onAir();
  r.link.refuseFrom = 3;
  r.run(10000);
  TEST_ASSERT_EQUAL(2, r.link.sent.size());
  ASSERT_POS(40, r.st().currentPos);
  ASSERT_POS(100, r.st().currentTiltPos);
  TEST_ASSERT_TRUE(r.b.isIdle());
}
static void test_only_stops_may_wait_for_the_radio() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  TEST_ASSERT_EQUAL_UINT16(0, r.lastSent().stopWaitMs);
  r.onAir();
  r.run(4100);
  // 6 s to the limit.
  TEST_ASSERT_EQUAL_UINT16(STOP_MAX_WAIT_MS, r.lastSent().stopWaitMs);
  Rig n;
  n.b.moveToTarget(95, -1, n.now);
  n.onAir();
  n.run(9600);
  // Half a second to it.
  TEST_ASSERT_UINT16_WITHIN(5, 250, n.lastSent().stopWaitMs);
  Rig m;
  m.b.restore(0, 0, 10, -1);
  goDown(m);
  TEST_ASSERT_EQUAL_UINT16(0, m.lastSent().stopWaitMs);
  m.b.sendCommand(somfy_commands::My, 1, 0, m.now);
  TEST_ASSERT_EQUAL_UINT16(STOP_MAX_WAIT_MS, m.lastSent().stopWaitMs);
  m.onAir();
  m.run(100);
  // Stopped, so this one goes to the favorite.
  m.b.sendCommand(somfy_commands::My, 1, 0, m.now);
  TEST_ASSERT_EQUAL(3, m.link.sent.size());
  TEST_ASSERT_EQUAL_UINT16(0, m.lastSent().stopWaitMs);
}
static void test_a_tilt_stop_may_wait_for_the_radio() {
  Rig r;
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::tiltonly;
  r.settings.tiltTime = 2000;
  r.b.restore(100, 0, -1, -1);
  r.b.sendTiltCommand(somfy_commands::Down, r.now);
  TEST_ASSERT_EQUAL_UINT16(0, r.lastSent().stopWaitMs);
  r.onAir();
  r.run(1000);
  // A second of tilt left.
  r.b.sendTiltCommand(somfy_commands::My, r.now);
  TEST_ASSERT_UINT16_WITHIN(10, 500, r.lastSent().stopWaitMs);
  r.onAir();
  r.run(100);
  // At rest, so this My stops nothing.
  r.b.sendTiltCommand(somfy_commands::My, r.now);
  TEST_ASSERT_EQUAL_UINT16(0, r.lastSent().stopWaitMs);
}
// Runs setMyPosition() from 0 % and ends the move's job.  How many long presses
// of My went out.
static int longMysAfter(Rig &r, int8_t tilt, tx_event_t moveEnd, tx_event_t tiltEnd) {
  TEST_ASSERT_TRUE(r.b.setMyPosition(40, tilt, r.now));
  const uint32_t move = r.lastSent().ticket;
  r.event(tx_event_t::started, move);
  r.run(300);
  r.event(moveEnd, move);
  size_t done = 1;
  for(int i = 0; i < 100; i++) {
    r.run(100);
    for(; done < r.link.sent.size(); done++) {
      const Sent job = r.link.sent[done];
      r.event(tx_event_t::started, job.ticket);
      r.event(job.cmd == somfy_commands::My ? tx_event_t::finished : tiltEnd, job.ticket);
    }
  }
  int longMys = 0;
  for(const Sent &job : r.link.sent)
    if(job.cmd == somfy_commands::My && job.repeat >= 35) longMys++;
  return longMys;
}
static void test_a_move_cut_short_sets_no_favorite() {
  Rig ok;
  ok.b.restore(0, 0, 70, -1);
  TEST_ASSERT_EQUAL(1, longMysAfter(ok, -1, tx_event_t::finished, tx_event_t::finished));
  ASSERT_POS(40, ok.st().myPos);
  Rig cut;
  cut.b.restore(0, 0, 70, -1);
  TEST_ASSERT_EQUAL(0, longMysAfter(cut, -1, tx_event_t::aborted, tx_event_t::finished));
  ASSERT_POS(70, cut.st().myPos);
  // It still moves and stops there: the motor may have heard the move.
  ASSERT_POS(40, cut.st().currentPos);
  TEST_ASSERT_EQUAL(2, cut.link.sent.size());
  ASSERT_CMD(somfy_commands::My, cut.lastSent().cmd);
}
static void test_a_tilt_cut_short_sets_no_favorite() {
  for(tx_event_t end : {tx_event_t::finished, tx_event_t::aborted}) {
    Rig r;
    r.settings.shadeType = shade_types::blind;
    r.settings.tiltType = tilt_types::tiltmotor;
    r.settings.tiltTime = 2000;
    r.b.restore(0, 0, 70, 0);
    TEST_ASSERT_EQUAL(end == tx_event_t::finished ? 1 : 0, longMysAfter(r, 50, tx_event_t::finished, end));
    ASSERT_POS(end == tx_event_t::finished ? 40 : 70, r.st().myPos);
  }
}
static void test_refused_stop_runs_on_to_the_limit() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(3900);
  r.link.refuseNext = true;
  r.run(200);
  TEST_ASSERT_EQUAL(1, r.link.sent.size());
  ASSERT_POS(100, r.st().target);
}
static void test_a_step_after_move_to_target_sends_no_stop() {
  // The stop at the target ends the positioning, so a later step stops by
  // itself.  A stop sent then would be a My to a still motor: its favorite.
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(4100);
  r.event(tx_event_t::finished, r.lastSent().ticket);
  const size_t before = r.link.sent.size();
  r.b.sendCommand(somfy_commands::StepDown, 1, 1, r.now);
  r.onAir();
  r.run(2000);
  TEST_ASSERT_EQUAL(before + 1, r.link.sent.size());
  ASSERT_CMD(somfy_commands::StepDown, r.lastSent().cmd);
  TEST_ASSERT_EQUAL_INT8(0, r.st().direction);
}
static void test_a_group_step_after_move_to_target_sends_no_stop() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(4100);
  const size_t before = r.link.sent.size();
  r.b.onGroupCommand(somfy_commands::StepDown, 1, 0, r.now);
  r.run(1000);
  ASSERT_POS(41, r.st().currentPos);
  TEST_ASSERT_EQUAL(before, r.link.sent.size());
}
static void test_toggle_on_a_56_bit_shade_sends_my() {
  Rig r;
  r.b.sendCommand(somfy_commands::Toggle, 1, 0, r.now);
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  r.remote.bitLength = 80;
  r.b.sendCommand(somfy_commands::Toggle, 1, 0, r.now);
  ASSERT_CMD(somfy_commands::Toggle, r.lastSent().cmd);
}
static void test_flipped_shade_sends_the_other_way() {
  Rig r;
  r.remote.flipCommands = true;
  r.b.sendCommand(somfy_commands::Up, 1, 0, r.now);
  // On air it is Down; the shade itself still heads for the top.
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  ASSERT_POS(0, r.st().target);
}

/*********************************************************************
 * Frames from remotes
 ********************************************************************/
static void test_remote_down_and_my_stop() {
  Rig r;
  r.press(somfy_commands::Down);
  ASSERT_POS(100, r.st().target);
  ASSERT_CMD(somfy_commands::Down, r.events.commands.back().cmd);
  TEST_ASSERT_EQUAL_STRING("remote", r.events.commands.back().source.c_str());
  // A remote's frame is already on air, so nothing is held.
  r.run(3000);
  ASSERT_POS(30, r.st().currentPos);
  r.press(somfy_commands::My);
  ASSERT_POS(30, r.st().target);
  r.run(100);
  TEST_ASSERT_EQUAL_INT8(0, r.st().direction);
  TEST_ASSERT_EQUAL(0, r.link.sent.size());
}
static void test_remote_my_when_idle_goes_to_the_favorite_after_half_a_second() {
  Rig r;
  r.b.restore(0, 0, 60, -1);
  r.press(somfy_commands::My);
  ASSERT_POS(0, r.st().target);
  r.wait(400);
  ASSERT_POS(0, r.st().target);
  r.wait(200);
  ASSERT_POS(60, r.st().target);
}
static void test_remote_my_waits_half_a_second_across_the_millis_wrap() {
  Rig r;
  r.b.restore(0, 0, 60, -1);
  r.now = 0xFFFFFFFF - 200;
  r.press(somfy_commands::My);
  // The deadline is past the wrap; it still waits for it.
  r.wait(300);
  ASSERT_POS(0, r.st().target);
  r.wait(300);
  ASSERT_POS(60, r.st().target);
}
static void test_remote_my_held_sets_the_favorite() {
  Rig r;
  r.b.restore(30, 0, 60, -1);
  r.press(somfy_commands::My, 35);
  r.wait(600);
  ASSERT_POS(30, r.st().myPos);
  ASSERT_POS(30, r.st().target);
  TEST_ASSERT_TRUE(r.events.saves > 0);
}
static void test_remote_held_up_on_a_tilt_motor_tilts() {
  Rig r;
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::tiltmotor;
  r.b.restore(50, 50, -1, -1);
  r.press(somfy_commands::Up);
  r.wait(600);
  // A short press moves the lift.
  ASSERT_POS(0, r.st().target);
  ASSERT_POS(50, r.st().tiltTarget);

  Rig h;
  h.settings.shadeType = shade_types::blind;
  h.settings.tiltType = tilt_types::tiltmotor;
  h.b.restore(50, 50, -1, -1);
  h.press(somfy_commands::Up, 15);
  h.wait(600);
  // A long one moves the tilt.
  ASSERT_POS(50, h.st().target);
  ASSERT_POS(0, h.st().tiltTarget);
}
static void test_remote_step_uses_the_frames_step_size() {
  Rig r;
  r.b.restore(50, 0, -1, -1);
  // A frame without a step size is one step.
  r.press(somfy_commands::StepDown);
  ASSERT_POS(51, r.st().target);
  // What this shade last sent doesn't matter.
  r.lastFrame.stepSize = 7;
  r.press(somfy_commands::StepDown, 0, ADDRESS, 3);
  // Steps count from where the shade is, still 50.
  ASSERT_POS(53, r.st().target);
}
static void test_a_held_step_button_steps_once() {
  // The repeats of a held step button are the same frame, so it steps once,
  // by the frame's step size, and nothing more once the press is over.
  Rig r;
  r.b.restore(50, 0, -1, -1);
  r.press(somfy_commands::StepDown, 20, ADDRESS, 2);
  ASSERT_POS(52, r.st().target);
  r.wait(1000);
  ASSERT_POS(52, r.st().target);
  ASSERT_POS(52, r.st().currentPos);
  TEST_ASSERT_EQUAL(1, r.events.commands.size());
}
static void test_web_step_uses_the_step_size_sent() {
  Rig r;
  r.b.restore(50, 0, -1, -1);
  r.b.sendCommand(somfy_commands::StepDown, 1, 3, r.now);
  TEST_ASSERT_EQUAL_UINT8(3, r.lastSent().stepSize);
  ASSERT_POS(53, r.st().target);
}
static void test_wind_blocks_a_remote_down() {
  Rig r;
  r.settings.sunSensor = true;
  r.sensorFrame(false, true);
  TEST_ASSERT_EQUAL(1, r.events.sensorFlags);
  TEST_ASSERT_TRUE(r.events.changed & SHADE_CHANGED_WINDY);
  r.press(somfy_commands::Down);
  ASSERT_POS(0, r.st().target);
}
static void test_a_single_sensor_frame_changes_nothing() {
  // One corrupted frame that passed the checksum mustn't raise a wind alarm.
  Rig r;
  r.b.restore(80, 0, -1, -1);
  r.sensorFrame(false, true, 1);
  TEST_ASSERT_EQUAL(0, r.events.sensorFlags);
  TEST_ASSERT_FALSE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::Windy));
  r.run(2100);
  ASSERT_POS(80, r.st().target);
}
static void test_a_single_sensor_frame_keeps_a_move_to_a_position() {
  // A frame the shade ignores mustn't cancel the stop at the target either,
  // or the motor runs on while the UI shows the target.
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(2000);
  r.sensorFrame(false, false, 1);
  r.run(2100);
  ASSERT_POS(40, r.st().currentPos);
  TEST_ASSERT_EQUAL(2, r.link.sent.size());
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
}
static void test_every_repeat_from_the_second_applies_the_status() {
  Rig r;
  r.sensorFrame(false, true, 4);
  TEST_ASSERT_TRUE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::Windy));
  TEST_ASSERT_EQUAL(3, r.events.sensorFlags);
}
static void test_wind_retracts_the_shade() {
  Rig r;
  r.b.restore(80, 0, -1, -1);
  r.sensorFrame(false, true);
  r.run(2100);
  ASSERT_POS(0, r.st().target);
}
static void test_sun_flag_frame_turns_it_on_and_saves() {
  Rig r;
  r.press(somfy_commands::SunFlag);
  TEST_ASSERT_TRUE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::SunFlag));
  TEST_ASSERT_EQUAL(1, r.events.saves);
  TEST_ASSERT_EQUAL(1, r.events.sensorFlags);
  r.press(somfy_commands::Flag);
  TEST_ASSERT_FALSE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::SunFlag));
}

/*********************************************************************
 * Integrated tilt
 ********************************************************************/
static void integrated(Rig &r) {
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::integrated;
  r.settings.tiltTime = 2000;
}
static void test_integrated_tilt_turns_the_slats_first() {
  Rig r;
  integrated(r);
  TEST_ASSERT_TRUE(r.b.moveToTarget(40, 100, r.now));
  r.onAir();
  r.run(1500);
  // Still turning the slats; the lift waits.
  ASSERT_POS(75, r.st().currentTiltPos);
  ASSERT_POS(0, r.st().currentPos);
  r.run(2500);
  ASSERT_POS(100, r.st().currentTiltPos);
  ASSERT_POS(20, r.st().currentPos);
  r.run(2100);
  ASSERT_POS(40, r.st().currentPos);
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  // The radio drops the stop and the shade runs on to 100%.
  r.event(tx_event_t::dropped, r.lastSent().ticket);
  r.run(6100);
  ASSERT_POS(100, r.st().currentPos);
}
static void test_today_integrated_tilt_turns_back_after_a_lift_target() {
  // today: moveToTarget without a tilt leaves the tilt target where it was,
  // so after the stop the shade turns its slats back with an Up.
  Rig r;
  integrated(r);
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(6100);
  TEST_ASSERT_EQUAL(3, r.link.sent.size());
  ASSERT_CMD(somfy_commands::My, r.link.sent[1].cmd);
  ASSERT_CMD(somfy_commands::Up, r.link.sent[2].cmd);
  ASSERT_POS(0, r.st().tiltTarget);
  r.onAir();
  r.run(2100);
  ASSERT_POS(0, r.st().currentTiltPos);
  ASSERT_POS(40, r.st().currentPos);
}

/*********************************************************************
 * Tilt-only shades: the lift stays all the way down
 ********************************************************************/
enum class Source { web, remote, group };
static const char *sourceName(Source src) {
  switch(src) {
    case Source::web: return "web";
    case Source::remote: return "remote";
    default: return "group";
  }
}
// A tilt-only shade whose favorite tilt is 30, and whose lift something has
// moved to 60.  moving starts the tilt turning first.
static void tiltOnly(Rig &r, bool moving) {
  r.settings.shadeType = shade_types::blind;
  r.settings.tiltType = tilt_types::tiltonly;
  r.b.restore(100, 50, -1, 30);
  if(moving) {
    r.b.onGroupCommand(somfy_commands::Down, 1, 0, r.now);
    r.run(500);
  }
  r.b.setPosition(60, -1);
}
static void tiltOnlyCommand(Rig &r, Source src, somfy_commands cmd) {
  switch(src) {
    case Source::web:
      r.b.sendCommand(cmd, 1, 0, r.now);
      r.onAir();
      break;
    case Source::remote:
      r.press(cmd);
      // Past the wait that tells a short press from a long one.
      r.wait(600);
      break;
    case Source::group:
      r.b.onGroupCommand(cmd, 1, 0, r.now);
      break;
  }
}
static void test_tilt_only_lift_stays_down_whatever_the_source() {
  const Source sources[] = {Source::web, Source::remote, Source::group};
  const somfy_commands cmds[] = {somfy_commands::Up, somfy_commands::Down, somfy_commands::My};
  for(Source src : sources) {
    for(somfy_commands cmd : cmds) {
      for(bool moving : {false, true}) {
        Rig r;
        tiltOnly(r, moving);
        tiltOnlyCommand(r, src, cmd);
        r.run(1000);
        char msg[64];
        snprintf(msg, sizeof(msg), "%s %s%s", sourceName(src), translateSomfyCommand(cmd).c_str(), moving ? " while moving" : "");
        TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 100, r.st().target, msg);
        TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 100, r.st().currentPos, msg);
        TEST_ASSERT_EQUAL_INT8_MESSAGE(0, r.st().direction, msg);
        // What the tilt does.
        if(cmd == somfy_commands::Up) TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 0, r.st().tiltTarget, msg);
        else if(cmd == somfy_commands::Down) TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 100, r.st().tiltTarget, msg);
        else if(!moving) TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 30, r.st().tiltTarget, msg);
      }
    }
  }
}

/*********************************************************************
 * Groups
 ********************************************************************/
static void test_group_down_and_step() {
  Rig r;
  r.b.onGroupCommand(somfy_commands::Down, 1, 0, r.now);
  ASSERT_POS(100, r.st().target);
  // A group command sends nothing itself.
  TEST_ASSERT_EQUAL(0, r.link.sent.size());
  Rig s;
  s.b.restore(50, 0, -1, -1);
  s.b.onGroupCommand(somfy_commands::StepDown, 1, 0, s.now);
  ASSERT_POS(51, s.st().target);
}
static void test_group_sun_flag_needs_a_sensor() {
  Rig r;
  r.b.onGroupCommand(somfy_commands::SunFlag, 1, 0, r.now);
  TEST_ASSERT_FALSE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::SunFlag));
  r.settings.sunSensor = true;
  r.b.onGroupCommand(somfy_commands::SunFlag, 1, 0, r.now);
  TEST_ASSERT_TRUE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::SunFlag));
  TEST_ASSERT_EQUAL(1, r.events.saves);
  // As for a frame, every group works its flags out again.
  TEST_ASSERT_EQUAL(1, r.events.sensorFlags);
  r.b.onGroupCommand(somfy_commands::Flag, 1, 0, r.now);
  TEST_ASSERT_FALSE(r.st().stateFlags & static_cast<uint8_t>(somfy_flags_t::SunFlag));
  TEST_ASSERT_EQUAL(2, r.events.sensorFlags);
}

/*********************************************************************
 * The favorite
 ********************************************************************/
static void test_set_favorite_here_is_committed_when_all_on_air() {
  Rig r;
  r.b.restore(30, 0, -1, -1);
  TEST_ASSERT_TRUE(r.b.setMyPosition(30, -1, r.now));
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  TEST_ASSERT_EQUAL_UINT8(35, r.lastSent().repeat);
  ASSERT_POS(30, r.st().myPos);
  const int saves = r.events.saves;
  r.event(tx_event_t::finished, r.lastSent().ticket);
  TEST_ASSERT_EQUAL(saves + 1, r.events.saves);
}
static void test_set_favorite_dropped_keeps_the_old_one() {
  Rig r;
  r.b.restore(30, 0, 70, -1);
  r.b.setMyPosition(30, -1, r.now);
  r.event(tx_event_t::dropped, r.lastSent().ticket);
  ASSERT_POS(70, r.st().myPos);
}
static void test_set_favorite_cut_short_keeps_the_old_one() {
  // By a flush, or a radio that stopped: the motor needs the whole long press.
  Rig r;
  r.b.restore(30, 0, 70, -1);
  r.b.setMyPosition(30, -1, r.now);
  r.onAir();
  r.event(tx_event_t::aborted, r.lastSent().ticket);
  ASSERT_POS(70, r.st().myPos);
  ASSERT_POS(30, r.st().currentPos);
}
static void test_a_move_cut_short_goes_on() {
  // The motor may have heard the first frames, whoever sent them.
  for(bool group : {false, true}) {
    Rig r;
    uint32_t ticket = 77;
    if(group) {
      r.b.onTxQueued(ticket, r.now);
      r.b.onGroupCommand(somfy_commands::Down, 1, ticket, r.now);
    }
    else {
      r.b.sendCommand(somfy_commands::Down, 1, 0, r.now);
      ticket = r.lastSent().ticket;
    }
    r.run(100);
    r.event(tx_event_t::started, ticket);
    r.event(tx_event_t::aborted, ticket);
    r.run(4000);
    ASSERT_POS(40, r.st().currentPos);
    ASSERT_POS(100, r.st().target);
  }
}
static void test_set_favorite_elsewhere_moves_there_first() {
  Rig r;
  TEST_ASSERT_TRUE(r.b.setMyPosition(40, -1, r.now));
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  r.onAir();
  r.run(4100);
  // The stop, then the long My 200 ms later that stores it.
  ASSERT_POS(40, r.st().myPos);
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  TEST_ASSERT_EQUAL_UINT8(35, r.lastSent().repeat);
  TEST_ASSERT_EQUAL_UINT16(200, r.lastSent().delayMs);
}
static void test_sim_my_favorite_moves_to_it() {
  Rig r;
  r.settings.simMy = true;
  r.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(r.b.moveToMyPosition(r.now));
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  ASSERT_POS(60, r.st().target);
}
static void test_my_command_to_the_favorite_uses_its_repeat() {
  Rig r;
  r.remote.repeats = 1;
  r.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 7, 0, r.now));
  TEST_ASSERT_EQUAL(1, r.link.sent.size());
  ASSERT_CMD(somfy_commands::My, r.lastSent().cmd);
  TEST_ASSERT_EQUAL_UINT8(7, r.lastSent().repeat);
  ASSERT_POS(60, r.st().target);
}
static void test_move_to_the_favorite_uses_the_shades_repeats() {
  Rig r;
  r.remote.repeats = 3;
  r.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(r.b.moveToMyPosition(r.now));
  TEST_ASSERT_EQUAL_UINT8(3, r.lastSent().repeat);
}
// 35 repeats is the long press that stores or clears the motor's favorite.
static void test_my_command_to_the_favorite_is_kept_below_a_long_press() {
  Rig r;
  r.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 34, 0, r.now));
  TEST_ASSERT_EQUAL_UINT8(34, r.lastSent().repeat);
  Rig l;
  l.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(l.b.sendCommand(somfy_commands::My, 40, 0, l.now));
  TEST_ASSERT_EQUAL_UINT8(34, l.lastSent().repeat);
}
// Sends a My as a client does, and expects a warning if nothing went out.
static void assertMySendsNothing(Rig &r) {
  const int warnings = espLogWarnings;
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 1, 0, r.now));
  TEST_ASSERT_EQUAL(0, r.link.sent.size());
  TEST_ASSERT_EQUAL(warnings + 1, espLogWarnings);
}
// The motor would take the My for a favorite the shade doesn't know about.
static void test_my_command_without_a_favorite_sends_nothing() {
  Rig r;
  assertMySendsNothing(r);
}
static void test_my_command_at_the_favorite_sends_nothing() {
  Rig r;
  r.b.restore(60, 0, 60, -1);
  assertMySendsNothing(r);
}
static void test_my_command_at_a_simulated_favorite_sends_nothing() {
  Rig tiltOnly;
  tiltOnly.settings.simMy = true;
  tiltOnly.settings.tiltType = tilt_types::tiltonly;
  tiltOnly.b.restore(100, 30, -1, 30);
  assertMySendsNothing(tiltOnly);
  // A tilt, but no favorite for it.
  Rig integrated;
  integrated.settings.simMy = true;
  integrated.settings.tiltType = tilt_types::integrated;
  integrated.b.restore(60, 0, 60, -1);
  assertMySendsNothing(integrated);
}
static void test_my_command_to_a_2_button_dry_contact_sends_nothing() {
  Rig r;
  r.settings.shadeType = shade_types::drycontact2;
  r.b.restore(0, 0, 60, -1);
  assertMySendsNothing(r);
}
static void test_my_command_that_is_sent_gives_no_warning() {
  Rig r;
  r.b.restore(0, 0, 60, -1);
  const int warnings = espLogWarnings;
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 1, 0, r.now));
  TEST_ASSERT_EQUAL(1, r.link.sent.size());
  TEST_ASSERT_EQUAL(warnings, espLogWarnings);
}
// The group or the remote has sent the My, the shade has nothing to send.
static void test_my_from_a_group_or_remote_gives_no_warning() {
  Rig r;
  r.settings.simMy = true;
  const int warnings = espLogWarnings;
  r.b.onGroupCommand(somfy_commands::My, 1, 0, r.now);
  r.press(somfy_commands::My);
  r.wait(600);
  TEST_ASSERT_EQUAL(0, r.link.sent.size());
  TEST_ASSERT_EQUAL(warnings, espLogWarnings);
}
static void test_my_command_to_a_simulated_favorite_uses_the_shades_repeats() {
  Rig r;
  r.settings.simMy = true;
  r.remote.repeats = 3;
  r.b.restore(0, 0, 60, -1);
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 7, 0, r.now));
  ASSERT_CMD(somfy_commands::Down, r.lastSent().cmd);
  TEST_ASSERT_EQUAL_UINT8(3, r.lastSent().repeat);
}
// At the lift favorite but not the tilt one: the My is still sent.
static void test_my_command_with_only_the_tilt_off_is_sent() {
  Rig r;
  r.settings.tiltType = tilt_types::integrated;
  r.b.restore(60, 0, 60, 30);
  TEST_ASSERT_TRUE(r.b.sendCommand(somfy_commands::My, 2, 0, r.now));
  TEST_ASSERT_EQUAL(1, r.link.sent.size());
  TEST_ASSERT_EQUAL_UINT8(2, r.lastSent().repeat);
}

/*********************************************************************
 * Dry contacts and one-button devices
 ********************************************************************/
static void test_garage_my_toggles_open_and_shut() {
  Rig r;
  r.settings.shadeType = shade_types::garage1;
  r.press(somfy_commands::My);
  ASSERT_POS(100, r.st().target);
  r.run(10100);
  r.press(somfy_commands::My);
  ASSERT_POS(0, r.st().target);
}

/*********************************************************************
 * Time, setup and the outside writers
 ********************************************************************/
static void test_travel_across_the_millis_wrap() {
  Rig r;
  r.now = 0xFFFFFFFF - 2000;
  r.press(somfy_commands::Down);
  r.run(5000);
  ASSERT_POS(50, r.st().currentPos);
}
static void test_restore_set_position_and_clear_tilt() {
  Rig r;
  r.b.restore(42.6f, 10.2f, 30, 5);
  ASSERT_POS(42.6f, r.st().currentPos);
  // The targets are the whole positions.
  TEST_ASSERT_EQUAL_FLOAT(42.0f, r.st().target);
  TEST_ASSERT_EQUAL_FLOAT(10.0f, r.st().tiltTarget);
  TEST_ASSERT_EQUAL_UINT16(0, r.events.changed);
  r.b.setPosition(70, -1);
  ASSERT_POS(70, r.st().currentPos);
  ASSERT_POS(70, r.st().target);
  ASSERT_POS(10.2f, r.st().currentTiltPos);
  TEST_ASSERT_TRUE(r.events.changed & SHADE_CHANGED_POSITION);
  r.b.clearTilt();
  TEST_ASSERT_EQUAL_FLOAT(0.0f, r.st().currentTiltPos);
  TEST_ASSERT_EQUAL_FLOAT(-1.0f, r.st().myTiltPos);
}

/*********************************************************************
 * What people are told
 ********************************************************************/
static void assertIssues(const Rig &r, std::vector<std::string> expected) { TEST_ASSERT_TRUE(r.events.issues == expected); }
static void test_a_lost_stop_is_an_issue() {
  Rig dropped;
  dropped.b.moveToTarget(40, -1, dropped.now);
  dropped.onAir();
  dropped.run(4100);
  assertIssues(dropped, {});
  TEST_ASSERT_TRUE(dropped.event(tx_event_t::dropped, dropped.lastSent().ticket));
  assertIssues(dropped, {ISSUE_STOP});
  Rig refused;
  refused.b.moveToTarget(40, -1, refused.now);
  refused.onAir();
  refused.run(3900);
  refused.link.refuseNext = true;
  refused.run(200);
  assertIssues(refused, {ISSUE_STOP});
}
static void test_a_lost_favorite_is_an_issue() {
  for(tx_event_t end : {tx_event_t::dropped, tx_event_t::aborted}) {
    Rig r;
    r.b.restore(30, 0, 70, -1);
    r.b.setMyPosition(30, -1, r.now);
    if(end == tx_event_t::aborted) r.onAir();
    TEST_ASSERT_TRUE(r.event(end, r.lastSent().ticket));
    assertIssues(r, {ISSUE_FAVORITE});
  }
  Rig refused;
  refused.b.restore(30, 0, 70, -1);
  refused.link.refuseNext = true;
  TEST_ASSERT_FALSE(refused.b.setMyPosition(30, -1, refused.now));
  assertIssues(refused, {ISSUE_FAVORITE});
}
// Such as a rolling code that can't be read, which the radio knows nothing of.
static void test_a_refused_stop_or_favorite_gives_the_reason() {
  Rig stop;
  stop.b.moveToTarget(40, -1, stop.now);
  stop.onAir();
  stop.run(3900);
  stop.link.refuseNext = true;
  stop.link.refuseWhy = "Why";
  stop.run(200);
  assertIssues(stop, {ISSUE_STOP});
  TEST_ASSERT_EQUAL_STRING("Why", stop.events.cause.why);
  TEST_ASSERT_TRUE(stop.events.cause.severity == issue_severity_t::error);
  Rig favorite;
  favorite.b.restore(30, 0, 70, -1);
  favorite.link.refuseNext = true;
  favorite.link.refuseWhy = "Why";
  TEST_ASSERT_FALSE(favorite.b.setMyPosition(30, -1, favorite.now));
  assertIssues(favorite, {ISSUE_FAVORITE});
  TEST_ASSERT_EQUAL_STRING("Why", favorite.events.cause.why);
  TEST_ASSERT_TRUE(favorite.events.cause.severity == issue_severity_t::error);
}
static void test_a_refused_command_is_one_issue() {
  Rig command;
  command.link.refuseNext = true;
  command.link.refuseWhy = "Why";
  TEST_ASSERT_FALSE(command.b.sendCommand(somfy_commands::Down, 1, 0, command.now));
  assertIssues(command, {ISSUE_NOT_SENT});
  TEST_ASSERT_EQUAL_STRING("Why", command.events.cause.why);
  Rig move;
  move.link.refuseNext = true;
  TEST_ASSERT_FALSE(move.b.moveToTarget(40, -1, move.now));
  assertIssues(move, {ISSUE_NOT_SENT});
  Rig tilt;
  tilt.settings.tiltType = tilt_types::tiltonly;
  tilt.link.refuseNext = true;
  TEST_ASSERT_FALSE(tilt.b.moveToTiltTarget(40, tilt.now));
  assertIssues(tilt, {ISSUE_NOT_SENT});
  // The move there is refused, so there is no long press to lose.
  Rig favorite;
  favorite.link.refuseNext = true;
  TEST_ASSERT_FALSE(favorite.b.setMyPosition(30, -1, favorite.now));
  assertIssues(favorite, {ISSUE_NOT_SENT});
}
// The caller reports it then, with the name of the shade or its group.
static void test_a_dropped_move_is_left_to_the_caller() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  TEST_ASSERT_FALSE(r.event(tx_event_t::dropped, r.lastSent().ticket));
  assertIssues(r, {});
}
// A group's stop has the group's ticket, and the shade never sent it.
static void test_a_lost_stop_of_a_group_is_the_shades_issue() {
  Rig r;
  r.b.moveToTarget(100, -1, r.now);
  r.onAir();
  r.run(3000);
  r.b.onGroupCommand(somfy_commands::My, 1, 77, r.now);
  TEST_ASSERT_TRUE(r.event(tx_event_t::dropped, 77));
  assertIssues(r, {ISSUE_STOP});
  // Nothing was lost on a shade that stood still.
  Rig still;
  still.b.onGroupCommand(somfy_commands::My, 1, 77, still.now);
  TEST_ASSERT_FALSE(still.event(tx_event_t::dropped, 77));
  assertIssues(still, {});
}
static void test_a_move_that_went_out_is_no_issue() {
  Rig r;
  r.b.moveToTarget(40, -1, r.now);
  r.onAir();
  r.run(4100);
  r.onAir();
  r.run(1000);
  assertIssues(r, {});
}

int main(int argc, char **argv) {
  UNITY_BEGIN();
  RUN_TEST(test_down_waits_for_the_radio_then_travels);
  RUN_TEST(test_refused_command_moves_nothing);
  RUN_TEST(test_hold_times_out_without_a_radio_event);
  RUN_TEST(test_gpio_command_moves_at_once);
  RUN_TEST(test_same_direction_again_stops_tracking);
  RUN_TEST(test_stop_from_the_web_works_through_the_echo);
  RUN_TEST(test_move_to_target_sends_a_stop_there);
  RUN_TEST(test_dropped_stop_runs_on_to_the_limit);
  RUN_TEST(test_a_move_dropped_with_its_stop_leaves_the_shade_where_it_is);
  RUN_TEST(test_a_dropped_stop_of_the_user_runs_on_to_the_limit);
  RUN_TEST(test_a_stop_of_the_user_that_went_out_stays);
  RUN_TEST(test_a_dropped_group_stop_runs_on_to_the_limit);
  RUN_TEST(test_a_dropped_stop_of_a_tilt_runs_the_tilt_on);
  RUN_TEST(test_a_stop_over_gpio_has_nothing_to_drop);
  RUN_TEST(test_a_dropped_stop_and_the_my_after_it);
  RUN_TEST(test_a_dropped_stop_with_the_tilt_move_after_it);
  RUN_TEST(test_a_dropped_stop_with_the_favorite_after_it);
  RUN_TEST(test_a_refused_tilt_after_a_stop_is_not_simulated);
  RUN_TEST(test_only_stops_may_wait_for_the_radio);
  RUN_TEST(test_a_tilt_stop_may_wait_for_the_radio);
  RUN_TEST(test_a_move_cut_short_sets_no_favorite);
  RUN_TEST(test_a_tilt_cut_short_sets_no_favorite);
  RUN_TEST(test_refused_stop_runs_on_to_the_limit);
  RUN_TEST(test_a_step_after_move_to_target_sends_no_stop);
  RUN_TEST(test_a_group_step_after_move_to_target_sends_no_stop);
  RUN_TEST(test_toggle_on_a_56_bit_shade_sends_my);
  RUN_TEST(test_flipped_shade_sends_the_other_way);
  RUN_TEST(test_remote_down_and_my_stop);
  RUN_TEST(test_remote_my_when_idle_goes_to_the_favorite_after_half_a_second);
  RUN_TEST(test_remote_my_waits_half_a_second_across_the_millis_wrap);
  RUN_TEST(test_remote_my_held_sets_the_favorite);
  RUN_TEST(test_remote_held_up_on_a_tilt_motor_tilts);
  RUN_TEST(test_remote_step_uses_the_frames_step_size);
  RUN_TEST(test_a_held_step_button_steps_once);
  RUN_TEST(test_web_step_uses_the_step_size_sent);
  RUN_TEST(test_wind_blocks_a_remote_down);
  RUN_TEST(test_wind_retracts_the_shade);
  RUN_TEST(test_a_single_sensor_frame_changes_nothing);
  RUN_TEST(test_a_single_sensor_frame_keeps_a_move_to_a_position);
  RUN_TEST(test_every_repeat_from_the_second_applies_the_status);
  RUN_TEST(test_sun_flag_frame_turns_it_on_and_saves);
  RUN_TEST(test_integrated_tilt_turns_the_slats_first);
  RUN_TEST(test_today_integrated_tilt_turns_back_after_a_lift_target);
  RUN_TEST(test_tilt_only_lift_stays_down_whatever_the_source);
  RUN_TEST(test_group_down_and_step);
  RUN_TEST(test_group_sun_flag_needs_a_sensor);
  RUN_TEST(test_set_favorite_here_is_committed_when_all_on_air);
  RUN_TEST(test_set_favorite_dropped_keeps_the_old_one);
  RUN_TEST(test_set_favorite_cut_short_keeps_the_old_one);
  RUN_TEST(test_a_move_cut_short_goes_on);
  RUN_TEST(test_set_favorite_elsewhere_moves_there_first);
  RUN_TEST(test_sim_my_favorite_moves_to_it);
  RUN_TEST(test_my_command_to_the_favorite_uses_its_repeat);
  RUN_TEST(test_move_to_the_favorite_uses_the_shades_repeats);
  RUN_TEST(test_my_command_to_the_favorite_is_kept_below_a_long_press);
  RUN_TEST(test_my_command_without_a_favorite_sends_nothing);
  RUN_TEST(test_my_command_at_the_favorite_sends_nothing);
  RUN_TEST(test_my_command_at_a_simulated_favorite_sends_nothing);
  RUN_TEST(test_my_command_to_a_2_button_dry_contact_sends_nothing);
  RUN_TEST(test_my_command_that_is_sent_gives_no_warning);
  RUN_TEST(test_my_from_a_group_or_remote_gives_no_warning);
  RUN_TEST(test_my_command_to_a_simulated_favorite_uses_the_shades_repeats);
  RUN_TEST(test_my_command_with_only_the_tilt_off_is_sent);
  RUN_TEST(test_garage_my_toggles_open_and_shut);
  RUN_TEST(test_travel_across_the_millis_wrap);
  RUN_TEST(test_restore_set_position_and_clear_tilt);
  RUN_TEST(test_a_lost_stop_is_an_issue);
  RUN_TEST(test_a_lost_favorite_is_an_issue);
  RUN_TEST(test_a_refused_stop_or_favorite_gives_the_reason);
  RUN_TEST(test_a_refused_command_is_one_issue);
  RUN_TEST(test_a_dropped_move_is_left_to_the_caller);
  RUN_TEST(test_a_lost_stop_of_a_group_is_the_shades_issue);
  RUN_TEST(test_a_move_that_went_out_is_no_issue);
  return UNITY_END();
}
