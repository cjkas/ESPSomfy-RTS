#include "RadioScheduler.h"
#include "esp_log.h"

// Logged as part of the radio code it came from.
static const char *TAG = "Somfy";

#define TX_EVENT_QUEUE_SIZE (TX_JOB_QUEUE_SIZE * 3)

// Whether a job fits with spaces slots free.  Normal jobs leave the reserved
// slots free for stops.
static bool admits(uint32_t spaces, bool priority) {
  return spaces > (priority ? 0u : (uint32_t)TX_RESERVED_SLOTS);
}
uint32_t RadioScheduler::submit(somfy_tx_job_t &job, bool priority, uint16_t delayMs, uint32_t now) {
  job.ticket = 0;
  if(this->suspendMask) {
    ESP_LOGW(TAG, "Radio TX suspended, dropping transmission");
    return 0;
  }
  if(!admits(TX_JOB_QUEUE_SIZE - this->count, priority)) {
    ESP_LOGE(TAG, "Radio TX queue full, dropping transmission");
    return 0;
  }
  if(!this->outcomesFit()) {
    ESP_LOGE(TAG, "Radio TX outcomes not collected, dropping transmission");
    return 0;
  }
  // 0 means no job so it is skipped on wrap.
  if(++this->lastTicket == 0) ++this->lastTicket;
  job.ticket = this->lastTicket;
  job.priority = priority;
  job.front = priority && !job.repeater && !this->waitingFor(job.frame.remoteAddress);
  job.queuedAt = now;
  job.delayMs = delayMs;
  job.heldMs = 0;
  // Front jobs go out in the order they came, ahead of the back.
  uint8_t at = this->count;
  if(job.front) {
    at = 0;
    while(at < this->count && this->jobs[at].front) at++;
  }
  for(uint8_t i = this->count; i > at; i--) this->jobs[i] = this->jobs[i - 1];
  this->jobs[at] = job;
  this->count++;
  return job.ticket;
}
bool RadioScheduler::hasRoom() const {
  return !this->suspendMask && admits(TX_JOB_QUEUE_SIZE - this->count, false) && this->outcomesFit();
}
bool RadioScheduler::outcomesFit() const {
  // Each job not yet ended reports at most two outcomes: started, then how it
  // ended.  Counting repeater frames too keeps this simple and errs safe.
  const uint32_t unended = this->count + (this->taken ? 1u : 0u) + 1u;
  return this->eventCount + 2u * unended <= TX_EVENT_QUEUE_SIZE;
}
bool RadioScheduler::waitingFor(uint32_t remoteAddress) const {
  for(uint8_t i = 0; i < this->count; i++) {
    if(!this->jobs[i].repeater && this->jobs[i].frame.remoteAddress == remoteAddress) return true;
  }
  return false;
}
void RadioScheduler::remove(uint8_t i) {
  for(; i + 1 < this->count; i++) this->jobs[i] = this->jobs[i + 1];
  this->count--;
}
bool RadioScheduler::next(uint32_t now, somfy_tx_job_t &job, uint32_t &waitMs) {
  waitMs = RADIO_WAIT_FOREVER;
  if(this->count == 0) return false;
  // Jobs go out in order, so a delayed job holds up the ones behind it.  A
  // front job queued meanwhile is ahead of it.
  const somfy_tx_job_t &head = this->jobs[0];
  if(head.delayMs != 0) {
    // The delay lets the motor settle, so it counts from the job ahead of it
    // going off air when that came after the job was queued.  Ages are unsigned
    // so this works across a millis() wrap.
    uint32_t waited = now - head.queuedAt;
    if(this->endedOnce && now - this->lastEnded < waited) waited = now - this->lastEnded;
    if(waited < head.delayMs) {
      waitMs = head.delayMs - waited;
      return false;
    }
  }
  job = head;
  this->remove(0);
  this->taken = job.ticket;
  this->takenFlushed = false;
  this->takenJob = job;
  return true;
}
void RadioScheduler::recovering(bool on, uint32_t now) {
  if(on) {
    this->recoverySince = now;
    return;
  }
  // A job queued meanwhile waited for less of it.
  const uint32_t took = now - this->recoverySince;
  auto hold = [now, took](somfy_tx_job_t &job) {
    const uint32_t age = now - job.queuedAt;
    job.heldMs += age < took ? age : took;
  };
  for(uint8_t i = 0; i < this->count; i++) hold(this->jobs[i]);
  hold(this->takenJob);
}
bool RadioScheduler::mayStart(uint32_t ticket) const {
  return this->keepSending(ticket) && !this->tooLate(this->takenJob);
}
bool RadioScheduler::start(uint32_t ticket, uint32_t now) {
  if(ticket == 0 || ticket != this->taken) return false;
  if(this->takenFlushed) {
    // Flushed after the radio task took it.
    this->post(tx_event_t::dropped, this->takenJob, now);
    this->taken = 0;
    return false;
  }
  if(this->tooLate(this->takenJob)) {
    this->drop(ticket, now);
    return false;
  }
  this->post(tx_event_t::started, this->takenJob, now);
  return true;
}
void RadioScheduler::drop(uint32_t ticket, uint32_t now) {
  if(ticket == 0 || ticket != this->taken) return;
  this->post(tx_event_t::dropped, this->takenJob, now);
  this->taken = 0;
  uint32_t missed = this->takenJob.shades;
  uint8_t kept = 0;
  for(uint8_t i = 0; i < this->count; i++) {
    const somfy_tx_job_t &job = this->jobs[i];
    if(job.repeater == this->takenJob.repeater &&
      (job.frame.remoteAddress == this->takenJob.frame.remoteAddress || (job.shades & missed))) {
      this->post(tx_event_t::dropped, job, now);
      missed |= job.shades;
      continue;
    }
    if(kept != i) this->jobs[kept] = job;
    kept++;
  }
  this->count = kept;
}
bool RadioScheduler::keepSending(uint32_t ticket) const {
  return ticket != 0 && ticket == this->taken && !this->takenFlushed;
}
void RadioScheduler::ended(uint32_t ticket, bool complete, uint32_t now) {
  if(ticket == 0 || ticket != this->taken) return;
  this->post(complete ? tx_event_t::finished : tx_event_t::aborted, this->takenJob, now);
  this->taken = 0;
  this->lastEnded = now;
  this->endedOnce = true;
}
void RadioScheduler::flush(uint32_t now) {
  // Every discarded job is reported as dropped.
  for(uint8_t i = 0; i < this->count; i++) this->post(tx_event_t::dropped, this->jobs[i], now);
  this->count = 0;
  if(this->taken) this->takenFlushed = true;
}
void RadioScheduler::suspend(uint8_t reason, uint32_t now) {
  this->suspendMask |= reason;
  this->flush(now);
}
void RadioScheduler::resume(uint8_t reason) { this->suspendMask &= ~reason; }
void RadioScheduler::post(tx_event_t type, const somfy_tx_job_t &job, uint32_t at) {
  // Repeater frames don't belong to any of our remotes.
  if(job.repeater) return;
  if(this->eventCount >= TX_EVENT_QUEUE_SIZE) {
    // submit() leaves room for every outcome so this can't happen short of a bug.
    ESP_LOGE(TAG, "Radio TX event queue full, outcome lost");
    return;
  }
  somfy_tx_event_t &evt = this->events[(this->eventHead + this->eventCount) % TX_EVENT_QUEUE_SIZE];
  evt.type = type;
  evt.cmd = job.frame.cmd;
  evt.remoteAddress = job.frame.remoteAddress;
  evt.ticket = job.ticket;
  evt.at = at;
  this->eventCount++;
}
bool RadioScheduler::popEvent(somfy_tx_event_t &evt) {
  if(this->eventCount == 0) return false;
  evt = this->events[this->eventHead];
  this->eventHead = (uint8_t)((this->eventHead + 1) % TX_EVENT_QUEUE_SIZE);
  this->eventCount--;
  return true;
}
