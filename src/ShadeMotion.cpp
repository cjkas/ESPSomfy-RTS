#include <algorithm>
#include "ShadeMotion.h"

float travelPosition(float startPos, int8_t dir, uint32_t elapsedMs, int32_t travelMs) {
  // Work in time travelled from the end we are moving away from: the start
  // position is turned into the time it would take to get there, the elapsed
  // time is added and the total is turned back into a position.  The addition
  // wraps like the uint32 millis() so it keeps working across a rollover.
  if(dir > 0) {
    if(travelMs == 0) return 100.0f;
    int32_t ms = (int32_t)floor((startPos / 100) * travelMs);
    ms += elapsedMs;
    ms = std::min(travelMs, ms);
    if(ms >= travelMs) return 100.0f;
    return std::min(std::max(0.0f, (float)ms / (float)travelMs), 1.0f) * 100;
  }
  if(dir < 0) {
    if(travelMs == 0) return 0.0f;
    int32_t ms = travelMs - (int32_t)floor((startPos / 100) * travelMs);
    ms += elapsedMs;
    ms = std::min(travelMs, ms);
    if(ms >= travelMs) return 0.0f;
    float pos = (1.0f - std::min(std::max(0.0f, (float)ms / (float)travelMs), 1.0f)) * 100;
    return pos <= 0.0f ? 0.0f : pos;
  }
  return startPos;
}
int8_t displayPosition(float pos, bool flip) {
  if(pos < 0) return -1;
  return static_cast<int8_t>(flip && pos >= 0.00f ? floor(100.0f - pos) : floor(pos));
}
int8_t requestedFavoriteTilt(int8_t requestTilt, tilt_types tilt, float myTiltPos, bool flip) {
  if(tilt == tilt_types::none) return -1;
  if(requestTilt >= 0) return requestTilt;
  return displayPosition(myTiltPos, flip);
}
float limitTarget(int8_t dir) { return dir > 0 ? 100.0f : 0.0f; }
uint32_t travelLeftMs(tilt_types tiltType, float pos, float tiltPos, int8_t dir, bool tilt,
    uint32_t upTime, uint32_t downTime, uint32_t tiltTime) {
  const float limit = limitTarget(dir);
  const uint32_t lift = static_cast<uint32_t>(fabs(limit - pos) / 100.0f * (dir > 0 ? downTime : upTime));
  const uint32_t slats = static_cast<uint32_t>(fabs(limit - tiltPos) / 100.0f * tiltTime);
  if(tiltType == tilt_types::integrated) return slats + lift;
  return tilt ? slats : lift;
}
uint16_t stopWaitMs(uint32_t leftMs) { return static_cast<uint16_t>(std::min<uint32_t>(leftMs / 2, STOP_MAX_WAIT_MS)); }
bool stepPosition(float pos, int8_t dir, uint32_t travelMs, uint16_t stepSize, uint8_t frameStepSize, float &out) {
  if(travelMs == 0 || stepSize == 0) return false;
  const float step = 100.0f / (static_cast<float>(travelMs) / static_cast<float>(stepSize * frameStepSize));
  out = dir > 0 ? std::min(100.0f, pos + step) : std::max(0.0f, pos - step);
  return true;
}
StepTargets stepTargets(tilt_types tilt, int8_t dir, float pos, float tiltPos,
    uint32_t upTime, uint32_t downTime, uint32_t tiltTime, uint16_t stepSize, uint8_t frameStepSize) {
  StepTargets t;
  if(stepSize == 0) return t;
  auto atEnd = [dir](float p) { return dir > 0 ? p >= 100.0f : p <= 0.0f; };
  const uint32_t liftTime = dir > 0 ? downTime : upTime;
  float step;
  if(tilt == tilt_types::integrated) {
    if(atEnd(tiltPos) && atEnd(pos)) return t;
    if(!atEnd(tiltPos)) {
      if(!stepPosition(tiltPos, dir, tiltTime, stepSize, frameStepSize, step)) return t;
      t.setLift = true;
      t.lift = pos;
      t.setTilt = true;
      t.tilt = step;
    }
    else {
      if(!stepPosition(pos, dir, liftTime, stepSize, frameStepSize, step)) return t;
      t.setLift = true;
      t.lift = step;
      t.setTilt = true;
      t.tilt = tiltPos;
    }
  }
  else if(tilt == tilt_types::tiltonly) {
    if(!stepPosition(tiltPos, dir, tiltTime, stepSize, frameStepSize, step)) return t;
    t.setTilt = true;
    t.tilt = step;
  }
  else {
    if(atEnd(pos)) {
      t.action = StepAction::none;
      return t;
    }
    if(!stepPosition(pos, dir, liftTime, stepSize, frameStepSize, step)) return t;
    t.setLift = true;
    t.lift = step;
  }
  t.action = StepAction::move;
  return t;
}
void TxHold::mark(uint32_t ticket, bool moving, uint32_t now) {
  if(ticket == 0 || this->ticket != 0 || moving) return;
  this->ticket = ticket;
  this->since = now;
}
bool TxHold::release(uint32_t ticket) {
  if(ticket == 0 || ticket != this->ticket) return false;
  this->ticket = 0;
  return true;
}
TxHoldCheck TxHold::check(bool moving, uint32_t now, uint32_t timeoutMs) {
  if(!this->held()) return TxHoldCheck::none;
  if(!moving) {
    // The command didn't set the shade moving so there is nothing to hold.
    this->clear();
    return TxHoldCheck::none;
  }
  if(!this->timedOut(now, timeoutMs)) return TxHoldCheck::holding;
  this->clear();
  return TxHoldCheck::expired;
}
void ShadeTxState::moveQueued(uint32_t ticket, bool moving, uint32_t now) {
  this->hold.mark(ticket, moving, now);
  if(ticket != 0) this->lastMove = ticket;
}
void ShadeTxState::stopSent(uint32_t ticket, uint32_t now, int8_t dir, bool tilt) {
  this->stopTicket = ticket;
  this->stopAt = now;
  this->stopDir = dir;
  this->stopTilt = tilt;
  // The stop itself may be held, when it came before the shade was seen moving.
  this->stopAfter = this->hold.ticket == ticket ? 0 : this->hold.ticket;
  this->lastMove = 0;
  this->stopLost = false;
}
void ShadeTxState::runOn(ShadeTxActions &act) const {
  act.runToLimit = true;
  act.limitDir = this->stopDir;
  act.limitTilt = this->stopTilt;
  act.limitSince = this->stopAt;
}
void ShadeTxState::setMySent(uint32_t ticket, float oldPos, float oldTiltPos) {
  this->myTicket = ticket;
  this->myOldPos = oldPos;
  this->myOldTiltPos = oldTiltPos;
}
ShadeTxActions ShadeTxState::onEvent(const somfy_tx_event_t &evt, bool moving) {
  ShadeTxActions act;
  if(evt.ticket == 0) return act;
  if(this->stopAfter == evt.ticket) {
    // Only now does the motor start, or it never does and there is nothing to
    // stop.
    this->stopAfter = 0;
    if(evt.type == tx_event_t::started) this->stopAt = evt.at;
    else this->stopTicket = 0;
  }
  if(this->hold.release(evt.ticket)) {
    if(evt.type == tx_event_t::started) {
      act.startMovement = true;
      act.startAt = evt.at;
    }
    else act.cancelMovement = true;
  }
  if(this->myTicket == evt.ticket && evt.type != tx_event_t::started) {
    this->myTicket = 0;
    // The motor only stores the favorite when it gets the whole long press.
    if(evt.type == tx_event_t::finished) act.commitMy = true;
    else {
      act.restoreMy = true;
      act.myOldPos = this->myOldPos;
      act.myOldTiltPos = this->myOldTiltPos;
    }
  }
  if(this->toMyTicket == evt.ticket && evt.type != tx_event_t::started) {
    this->toMyTicket = 0;
    act.forgetMy = evt.type != tx_event_t::finished;
  }
  if(this->lastMove == evt.ticket) {
    this->lastMove = 0;
    if(this->stopLost && evt.type != tx_event_t::started) {
      // Neither the stop nor the move after it reached the motor.
      act.cancelMovement = true;
      this->runOn(act);
    }
    this->stopLost = false;
  }
  if(this->stopTicket == evt.ticket) {
    this->stopTicket = 0;
    if(evt.type == tx_event_t::dropped) {
      // The motor never got the stop and is still running, unless something has
      // moved the shade since.  When that is a job still waiting, its outcome
      // decides.
      if(moving) this->stopLost = this->lastMove != 0;
      else {
        // A job held for a shade that isn't moving (the long press that stores a
        // favorite) has nothing to hold, and mustn't end this run.
        this->hold.clear();
        this->runOn(act);
      }
    }
  }
  return act;
}
uint8_t liftRepeats(tilt_types tilt, uint8_t repeat) {
  return tilt == tilt_types::euromode && repeat < EURO_LIFT_REPEATS ? EURO_LIFT_REPEATS : repeat;
}
uint8_t groupRepeats(somfy_commands cmd, const tilt_types *tilts, uint8_t count, uint8_t repeat) {
  if(cmd != somfy_commands::Up && cmd != somfy_commands::Down) return repeat;
  uint8_t longest = repeat;
  for(uint8_t i = 0; i < count; i++) {
    if(tilts[i] == tilt_types::tiltmotor) return repeat;
    const uint8_t needed = liftRepeats(tilts[i], repeat);
    if(needed > longest) longest = needed;
  }
  return longest;
}
