#include <Preferences.h>
#include <ELECHOUSE_CC1101_SRC_DRV.h>
#include <SPI.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <atomic>
#include <iterator>
#include <esp_chip_info.h>
#include "driver/gpio.h"
#include "esp_private/esp_gpio_reserve.h"
#if defined(CONFIG_SPIRAM_MODE_OCT)
#include "esp_psram.h"
#endif
#include "esp_log.h"
#include "Utils.h"
#include "RadioReadiness.h"
#include "RadioSetup.h"
#include "BootPins.h"
#include "PinOffer.h"
#include "ConfigSettings.h"
#include "IssueReport.h"
#include "Somfy.h"
#include "outputs/ProtoSocket.h"
#include "ProtoSync.h"

static const char *TAG = "Somfy";

extern SomfyShadeController somfy;
extern ConfigSettings settings;

uint8_t rxmode = 0;  // Indicates whether the radio is in receive mode.  Just to ensure there isn't more than one interrupt hooked.
#if defined(ESP8266)
    #define RECEIVE_ATTR ICACHE_RAM_ATTR
#elif defined(ESP32)
    #define RECEIVE_ATTR IRAM_ATTR
#else
    #define RECEIVE_ATTR
#endif
#define TX_QUEUE_DELAY 100
#define TX_TASK_PRIORITY 5
#define TX_TASK_STACK 5120  // The CC1101 setup runs on it too, to recover the radio.
#define TX_RX_IDLE_WAIT 300  // Max ms a repeater frame waits for an incoming frame to finish.
// Serializes all access to the CC1101 (SPI) and the TX/RX pins between the
// radio task, the main loop and the async web server task.
static SemaphoreHandle_t radioMutex = nullptr;
// Serializes every call into the RadioScheduler.  The radio task, the main loop
// and the async web server task all use it.
static SemaphoreHandle_t txQueueMutex = nullptr;
static TaskHandle_t txTaskHandle = nullptr;
// Number of tasks waiting for the radio to reconfigure it.  A job in flight
// stops after its current frame so they never wait for a whole transmission.
static std::atomic<uint32_t> txPreemptWaiters{0};
struct RadioLock {
  bool locked = true;  // Before the mutex exists there is nothing to serialize against.
  bool owned = false;
  // preempt cuts short a transmission in flight instead of waiting for it.
  RadioLock(TickType_t wait = portMAX_DELAY, bool preempt = false) {
    if(!radioMutex) return;
    if(preempt) ++txPreemptWaiters;
    locked = owned = xSemaphoreTakeRecursive(radioMutex, wait) == pdTRUE;
    if(preempt) --txPreemptWaiters;
  }
  ~RadioLock() { if(owned) xSemaphoreGiveRecursive(radioMutex); }
};
struct TxQueueLock {
  TxQueueLock() { if(txQueueMutex) xSemaphoreTake(txQueueMutex, portMAX_DELAY); }
  ~TxQueueLock() { if(txQueueMutex) xSemaphoreGive(txQueueMutex); }
};
// Raises the radio task above everything else on its core for one whole
// transmission: the wake-up pulse, every frame and the silences between them.
// The bits are timed with busy waits, so a task that preempts the radio task
// mid-frame corrupts the frame, and a stretched silence makes the motor take
// the repeats for separate short presses: a venetian blind then only tilts a
// slat step instead of travelling.  Boosting per frame is not enough, because
// a starved task then runs in the silences.
// In the 4.x builds lwIP's tcpip thread and async_tcp run on core 0, so they
// don't reach the radio task here.  What can still preempt it on its core is
// arduino_events (ESP_TASKD_EVENT_PRIO - 1, network events) and the IPC task.
// The fix was found on 3.0.14, where the frames were sent from loop(); there
// is no measurement on 4.x showing it is needed, it is a guard against those.
// Only on dual-core chips: on a single core it would hold up WiFi for the
// whole transmission.
#ifndef TX_BOOST_PRIORITY
#define TX_BOOST_PRIORITY (configMAX_PRIORITIES - 1)
#endif
struct TxPriorityBoost {
#if CONFIG_FREERTOS_UNICORE
  TxPriorityBoost() {}
#else
  TxPriorityBoost() { vTaskPrioritySet(NULL, TX_BOOST_PRIORITY); }
  // Back to the task's own priority, not what uxTaskPriorityGet() said: that
  // can be one inherited through a mutex, and restoring it would keep it.
  ~TxPriorityBoost() { vTaskPrioritySet(NULL, TX_TASK_PRIORITY); }
#endif
  TxPriorityBoost(const TxPriorityBoost&) = delete;
  TxPriorityBoost& operator=(const TxPriorityBoost&) = delete;
};
// Whether this chip has the pin, can drive it when `output`, and it isn't one
// the IDF reserved at start-up: the flash and PSRAM pins, which hang the chip
// when the radio takes them over (#140).  esp_gpio_is_reserved() is in the
// IDF's esp_private headers, so recheck it when the IDF is upgraded.  The web
// UI offers the pins it passes, less the ones PinOffer.h avoids.
static_assert(PIN_OFFER_COUNT == SOC_GPIO_PIN_COUNT, "PinOffer.h has the wrong GPIO count for this chip");
bool chipPinUsable(uint8_t pin, bool output) {
  if(pin >= SOC_GPIO_PIN_COUNT || !GPIO_IS_VALID_GPIO(pin)) return false;
  if(output && !GPIO_IS_VALID_OUTPUT_GPIO(pin)) return false;
#if defined(CONFIG_IDF_TARGET_ESP32S3) && defined(CONFIG_SPIRAM_MODE_OCT)
  // Octal PSRAM's data lines and DQS.  The IDF doesn't reserve them: on an
  // N16R8 board they were still offered while the PSRAM ran on them.
  if(pin >= 33 && pin <= 37 && esp_psram_is_initialized()) return false;
#endif
  return !esp_gpio_is_reserved(BIT64(pin));
}
static int interruptPin = 0;
static volatile bool noiseDetected = false;
static volatile unsigned long noiseStart = 0;
static volatile uint32_t noiseCount = 0;
uint8_t radioBitLength = 56;
void somfy_frame_t::decodeFrame(somfy_rx_t *rx) {
  this->hwsync = rx->cpt_synchro_hw;
  this->pulseCount = rx->pulseCount;
  this->bitLength = rx->bit_length;
  {
    // Don't stall the main loop behind a transmission just to read the RSSI.
    // The frame object is reused so clear the RSSI rather than reporting a stale one.
    RadioLock lock(0);
    if(lock.locked) ELECHOUSE_cc1101.clearFailed();
    const int level = lock.locked ? ELECHOUSE_cc1101.getRssi() : 0;
    this->rssi = lock.locked && !ELECHOUSE_cc1101.failed() ? level : 0;
  }
  this->decodeFrame(rx->payload);
}
// Transceiver Implementation
static somfy_rx_t somfy_rx;
static somfy_rx_queue_t rx_queue;
static somfy_tx_queue_t tx_queue;
void somfy_rx_queue_t::init() { 
  ESP_LOGD(TAG, "Initializing RX Queue");
  for (uint8_t i = 0; i < MAX_RX_BUFFER; i++)
    this->items[i].clear();
  memset(&this->index[0], 0xFF, MAX_RX_BUFFER);
  this->length = 0;
}
bool somfy_rx_queue_t::pop(somfy_rx_t *rx) {
  // Read off the data from the oldest index.
  //Serial.println("Popping RX Queue");
  for(int8_t i = MAX_RX_BUFFER - 1; i >= 0; i--) {
    if(this->index[i] < MAX_RX_BUFFER) {
      uint8_t ndx = this->index[i];
      memcpy(rx, &this->items[this->index[i]], sizeof(somfy_rx_t));
      this->items[ndx].clear();
      if(this->length > 0) this->length--;
      this->index[i] = 255;
      return true;      
    }
  }
  return false;
}
void Transceiver::sendFrame(byte *frame, uint8_t sync, uint8_t bitLength) {
  if(!this->_sends) return;
  uint32_t pin = 1 << this->config.TXPin;
  if (sync == 2 || sync == 12) {  // Only with the first frame.  Repeats do not get a wakeup pulse.
    // All information online for the wakeup pulse appears to be incorrect.  While there is a wakeup
    // pulse it only sends an initial pulse.  There is no further delay after this.
    
    // Wake-up pulse
    //Serial.printf("Sending wakeup pulse: %d\n", sync);
    REG_WRITE(GPIO_OUT_W1TS_REG, pin);
    delayMicroseconds(10920);
    //delayMicroseconds(9415);
    
    // There is no silence after the wakeup pulse.  I tested this with Telis and no silence
    // was detected.  I suspect that for some battery powered shades the shade would go back
    // to sleep from the time of the initial pulse while the silence was occurring.
    REG_WRITE(GPIO_OUT_W1TC_REG, pin);
    delayMicroseconds(7357);
    //delayMicroseconds(9565);
    //delay(80);
  }
  // Depending on the bitness of the protocol we will be sending a different hwsync.
  // 56-bit 2 pulses for the first frame and 7 for the repeats
  // 80-bit 24 pulses for the first frame and 14 pulses for the repeats
  for (int i = 0; i < sync; i++) {
    REG_WRITE(GPIO_OUT_W1TS_REG, pin);
    delayMicroseconds(4 * SYMBOL);
    REG_WRITE(GPIO_OUT_W1TC_REG, pin);
    delayMicroseconds(4 * SYMBOL);
  }
  // Software sync
  REG_WRITE(GPIO_OUT_W1TS_REG, pin);
  //delayMicroseconds(4450); -- Initial timing.
  delayMicroseconds(4850);
  // Start 0
  REG_WRITE(GPIO_OUT_W1TC_REG, pin);
  delayMicroseconds(SYMBOL);
  // Payload starting with the most significant bit.  The frame is always supplied in 80 bits
  // but if the protocol is calling for 56 bits it will only send 56 bits of the frame.
  uint8_t last_bit = 0;
  for (byte i = 0; i < bitLength; i++) {
    if (((frame[i / 8] >> (7 - (i % 8))) & 1) == 1) {
      REG_WRITE(GPIO_OUT_W1TC_REG, pin);
      delayMicroseconds(SYMBOL);
      REG_WRITE(GPIO_OUT_W1TS_REG, pin);
      delayMicroseconds(SYMBOL);
      last_bit = 1;
    } else {
      REG_WRITE(GPIO_OUT_W1TS_REG, pin);
      delayMicroseconds(SYMBOL);
      REG_WRITE(GPIO_OUT_W1TC_REG, pin);
      delayMicroseconds(SYMBOL);
      last_bit = 0;
    }
  }
  // End with a 0 no matter what.  This accommodates the 56-bit protocol by telling the
  // motor that there are no more follow on bits.
  if(last_bit == 0) {
    REG_WRITE(GPIO_OUT_W1TS_REG, pin);
    //delayMicroseconds(SYMBOL);
  }
    
  // Inter-frame silence for 56-bit protocols are around 34ms.  However, an 80 bit protocol should
  // reduce this by the transmission of SYMBOL * 24 or 15,360us
  REG_WRITE(GPIO_OUT_W1TC_REG, pin);
  // Below are the original calculations for inter-frame silence.  However, when actually inspecting this from
  // the remote it appears to be closer to 27500us.  The delayMicoseconds call cannot be called with
  // values larger than 16383.
  if(bitLength != 80) {
    delayMicroseconds(13717);
    delayMicroseconds(13717);
  }
}
void RECEIVE_ATTR Transceiver::handleReceive() {
    if (noiseDetected) return;
    if (somfy.transceiver.config.noiseDetection) {
        unsigned long now = millis();
        if (noiseStart == 0) noiseStart = now;
        if (now - noiseStart >= 10000) {
            noiseStart = now;
            noiseCount = 0;
        }
        noiseCount++;
        if (noiseCount > 100) {
            gpio_intr_disable((gpio_num_t)interruptPin);
            noiseDetected = true;
            return;
        }
    }
    static unsigned long last_time = 0;
    const long time = micros();
    const unsigned int duration = time - last_time;
    const PulseResult result = decodePulse(somfy_rx, duration);
    if (result == PulseResult::glitch) return;
    last_time = time;
    if (result == PulseResult::frame) {
        // Since we are operating within the interrupt all data really needs to be static
        // for the handoff to the frame decoder.  For this reason we are buffering up to
        // 3 total frames.  Althought it may not matter considering the length of a packet
        // will likely not push over the loop timing.  For now lets assume that there
        // may be some pressure on the loop for features.
        if(rx_queue.length >= MAX_RX_BUFFER) {
          // We have overflowed the buffer simply empty the last item
          // in this instance we will simply throw it away.
          uint8_t ndx = rx_queue.index[MAX_RX_BUFFER - 1];
          if(ndx < MAX_RX_BUFFER) rx_queue.items[ndx].pulseCount = 0;
          //memset(&this->items[ndx], 0x00, sizeof(somfy_rx_t));
          rx_queue.index[MAX_RX_BUFFER - 1] = 255;
          rx_queue.length--;
        }
        uint8_t first = 0;
        // Place this record in the first empty slot.  There will
        // be one since we cleared a space above should there
        // be an overflow.
        for(uint8_t i = 0; i < MAX_RX_BUFFER; i++) {
          if(rx_queue.items[i].pulseCount == 0) {
            first = i;
            memcpy(&rx_queue.items[i], &somfy_rx, sizeof(somfy_rx_t));
            break;
          }
        }
        // Move the index so that it is the at position 0.  The oldest item will fall off.
        for(uint8_t i = MAX_RX_BUFFER - 1; i > 0; i--) {
          rx_queue.index[i] = rx_queue.index[i - 1];
        }
        rx_queue.length++;
        rx_queue.index[0] = first;
        memset(&somfy_rx.payload, 0x00, sizeof(somfy_rx.payload));
        somfy_rx.cpt_synchro_hw = 0;
        somfy_rx.previous_bit = 0x00;
        somfy_rx.waiting_half_symbol = false;
        somfy_rx.cpt_bits = 0;
        somfy_rx.pulseCount = 0;
        somfy_rx.status = waiting_synchro;
    }
}
float currFreq = 433.0f;
int currRSSI = -100;
float markFreq = 433.0f;
int markRSSI = -100;
uint32_t lastScan = 0;
static uint32_t scanStart = 0;
// Scan state changes made off loop() (the web handlers and apply() run on
// async_tcp) are only flagged here.  The socket's frame buffer is shared, so
// loop() sends the event.
static std::atomic<bool> scanEmitPending{false};
// A scan nobody ended (closed browser tab) stops on its own after this long so
// the radio doesn't stay unable to transmit.
#define SCAN_MAX_MS 300000
bool Transceiver::beginFrequencyScan() {
  if(!this->available()) return false;
  // The scan retunes the radio so nothing may transmit until it ends.  This
  // also aborts a transmission in flight so the lock below is never held long.
  this->suspendTx(TX_SUSPEND_SCAN);
  RadioLock lock(portMAX_DELAY, true);
  if(!this->available()) {
    // The job that was on its way out found a fault.  Suspended, the radio
    // would never be set up again.
    this->resumeTx(TX_SUSPEND_SCAN);
    return false;
  }
  this->disableReceive();
  rxmode = 3;
  scanStart = millis();
  pinMode(this->config.RXPin, INPUT);
  interruptPin = digitalPinToInterrupt(this->config.RXPin);
  ELECHOUSE_cc1101.clearFailed();
  ELECHOUSE_cc1101.setRxBW(this->config.rxBandwidth);              // Set the Receive Bandwidth in kHz. Value from 58.03 to 812.50. Default is 812.50 kHz.
  ELECHOUSE_cc1101.SetRx();
  markFreq = currFreq = 433.0f;
  markRSSI = -100;
  ELECHOUSE_cc1101.setMHZ(currFreq);
  ESP_LOGD(TAG, "Begin frequency scan on Pin #%d", this->config.RXPin);
  attachInterrupt(interruptPin, handleReceive, CHANGE);
  scanEmitPending = true;
  return true;
}
void Transceiver::processFrequencyScan(bool received) {
  RadioLock lock;
  if(this->available() && rxmode == 3) {
    ELECHOUSE_cc1101.clearFailed();
    if(received) {
      currRSSI = ELECHOUSE_cc1101.getRssi();
      if((long)(markFreq * 100) == (long)(currFreq * 100)) {
        markRSSI = currRSSI;
      }
      else if(currRSSI >-75) {
        if(currRSSI > markRSSI) {
          markRSSI = currRSSI;
          markFreq = currFreq;
        }
      }
    }
    else {
      currRSSI = -100;
    }
    
    if(millis() - lastScan > 100 && (somfy_rx.status == waiting_synchro || noiseDetected)) {
      lastScan = millis();
      this->emitFrequencyScan();
      currFreq += 0.01f;
      if(currFreq > 434.0f) currFreq = 433.0f;
      ELECHOUSE_cc1101.setMHZ(currFreq);
    }
  }
}
void Transceiver::endFrequencyScan() {
  RadioLock lock;
  if(rxmode == 3) {
    rxmode = 0;
    if(interruptPin > 0) detachInterrupt(interruptPin); 
    interruptPin = 0;
    this->config.apply();
    scanEmitPending = true;
  }
  // Even if something else already ended the scan, nothing may keep TX suspended.
  this->resumeTx(TX_SUSPEND_SCAN);
}
void Transceiver::emitFrequencyScan() {
  if(protoSocket.subscribed(proto_feed_t::frequencyScan)) {
    ProtoWriter w = protoSocket.beginFeed(proto_type_t::frequencyScan);
    w.add(proto_field_t::scanning, rxmode == 3);
    w.add(proto_field_t::testFreq, currFreq);
    w.add(proto_field_t::testRssi, (int32_t)currRSSI);
    w.add(proto_field_t::frequency, markFreq);
    w.add(proto_field_t::rssi, (int32_t)markRSSI);
    protoSocket.endFeed(proto_feed_t::frequencyScan);
  }
}
bool Transceiver::receive(somfy_rx_t *rx) {
    // Check to see if there is anything in the buffer
    if(rx_queue.length > 0) {
      //Serial.printf("Processing receive %d\n", rx_queue.length);
      rx_queue.pop(rx);
      this->frame.decodeFrame(rx);
      if(this->frame.valid) {
        ESP_LOGI(TAG, "RX ADDR:%d CMD:%s RAW_CMD:0x%X KEY:0x%02X PROTO:%u",
            this->frame.remoteAddress, translateSomfyCommand(this->frame.cmd).c_str(),
            this->frame.rawCmd, this->frame.encKey, (uint8_t)this->frame.proto);
      }
      this->emitFrame(&this->frame, rx);
      return this->frame.valid;
    }
    return false;
}
void Transceiver::emitFrame(somfy_frame_t *frame, somfy_rx_t *rx) {
  // The largest event: every pulse as up to 10 digits and a comma, plus the
  // other fields and framing.
  static_assert(MAX_TIMINGS * 11 + 512 <= PROTO_MAX_FRAME, "a frame event can outgrow the socket's frame buffer");
  if(protoSocket.subscribed(proto_feed_t::frames)) {
    ProtoWriter w = protoSocket.beginFeed(proto_type_t::frame);
    w.add(proto_field_t::encKey, frame->encKey);
    w.add(proto_field_t::remoteAddress, (uint32_t)frame->remoteAddress);
    w.add(proto_field_t::lastRollingCode, (uint32_t)frame->rollingCode);
    w.add(proto_field_t::command, translateSomfyCommand(frame->cmd).c_str());
    w.add(proto_field_t::rawCmd, frame->rawCmd);
    w.add(proto_field_t::rssi, (int32_t)frame->rssi);
    w.add(proto_field_t::bits, rx ? rx->bit_length : (uint8_t)0);
    w.add(proto_field_t::proto, static_cast<uint8_t>(frame->proto));
    w.add(proto_field_t::valid, frame->valid);
    w.add(proto_field_t::hwsync, frame->hwsync);
    if(frame->cmd == somfy_commands::StepUp || frame->cmd == somfy_commands::StepDown) w.add(proto_field_t::stepSize, frame->stepSize);
    if(rx && rx->pulseCount) {
      w.beginList(proto_field_t::pulses);
      for(uint16_t i = 0; i < rx->pulseCount; i++) w.item(rx->pulses[i]);
      w.endList();
    }
    protoSocket.endFeed(proto_feed_t::frames);
  }
}
void Transceiver::clearReceived(void) {
    //packet_received = false;
    //memset(receive_buffer, 0x00, sizeof(receive_buffer));
    if(this->available())
      //attachInterrupt(interruptPin, handleReceive, FALLING);
      attachInterrupt(interruptPin, handleReceive, CHANGE);
}
static uint8_t readMarcState() { return ELECHOUSE_cc1101.SpiReadStatus(CC1101_MARCSTATE); }
void Transceiver::enableReceive(void) {
    // One that only didn't receive may do so now.
    if(this->_sends) this->setFault(this->startReceive());
}
radio_fault_t Transceiver::startReceive() {
    uint32_t timing = millis();
    if(rxmode > 0) return radio_fault_t::none;
    rxmode = 1;
    pinMode(this->config.RXPin, INPUT);
    interruptPin = digitalPinToInterrupt(this->config.RXPin);
    // One missed switch into RX is retried from idle before the radio is
    // given up as unavailable.
    for(uint8_t attempt = 0;; attempt++) {
      ELECHOUSE_cc1101.clearFailed();
      ELECHOUSE_cc1101.SetRx();
      const uint8_t state = radioWaitForState(RADIO_MARCSTATE_RX, RADIO_RX_WAIT_US, readMarcState, micros, []() { delay(1); });
      const rx_outcome_t outcome = radioRxOutcome(state, attempt, RADIO_RX_ATTEMPTS);
      if(outcome == rx_outcome_t::ready) break;
      ELECHOUSE_cc1101.setSidle();
      // A recovery fails the same way every time, so only what is new is logged.
      if(this->fault() == radio_fault_t::none) ESP_LOGW(TAG, "CC1101 MARCSTATE=0x%02X, not RX", state);
      if(outcome == rx_outcome_t::retry) continue;
      interruptPin = 0;
      rxmode = 0;
      return ELECHOUSE_cc1101.failed() ? radio_fault_t::not_responding : radio_fault_t::receive;
    }
    //attachInterrupt(interruptPin, handleReceive, FALLING);
    attachInterrupt(interruptPin, handleReceive, CHANGE);
    ESP_LOGD(TAG, "Enabled receive on Pin #%d Timing: %ld", this->config.RXPin, millis() - timing);
    return radio_fault_t::none;
}
void Transceiver::disableReceive(void) { 
  rxmode = 0;
  if(interruptPin > 0) detachInterrupt(interruptPin); 
  interruptPin = 0;
  
}
void Transceiver::setConfig(const transceiver_config_t &cfg) {
  // Swap the whole config in, save it and set the radio up with it once any
  // transmission in flight has stopped, all under one lock, so the radio task
  // never sees a half updated config or transmits before the radio is set up
  // for the new one.  Queued jobs are kept and go out with the new settings.
  // Saving first means a radio that locks up while applying comes back with
  // the new config after the reboot.
  RadioLock lock(portMAX_DELAY, true);
  transceiver_config_t next = cfg;
  next.applyBoardPins();
  // apply() never set up a TX pin the chip can't use, so there is nothing to
  // release, and touching a flash pin hangs the chip (#140).
  if(this->config.enabled && this->config.TXPin != next.TXPin && chipPinUsable(this->config.TXPin, true))
    pinMode(this->config.TXPin, INPUT);
  // available() and mayTransmit() are read without the lock: they must never
  // pair the new pins with the old pins' verdict.  apply() sets them again.
  _available = _sends = false;
  this->config = next;
  this->config.save();
  this->config.apply();
}
bool Transceiver::usesPin(uint8_t pin) {
  if(BoardProfile::usesPin(pin)) return true;
  if(this->config.enabled) {
    if(this->config.SCKPin == pin ||
      this->config.TXPin == pin ||
      this->config.RXPin == pin ||
      this->config.MOSIPin == pin ||
      this->config.MISOPin == pin ||
      this->config.CSNPin == pin)
      return true;
  }
  return false;  
}
bool Transceiver::end() {
    // Nothing may transmit (and re-enable receive) after this.  It is not
    // resumed since the only caller is OTA, which reboots when the upload
    // completes, fails or is abandoned.
    this->suspendTx(TX_SUSPEND_OTA);
    RadioLock lock(portMAX_DELAY, true);
    this->disableReceive();
    return true;
}
static void putPins(Preferences &pref, const radio_pins_t &pins) {
    pref.putUChar("TXPin", pins.tx);
    pref.putUChar("RXPin", pins.rx);
    pref.putUChar("SCKPin", pins.sck);
    pref.putUChar("MOSIPin", pins.mosi);
    pref.putUChar("MISOPin", pins.miso);
    pref.putUChar("CSNPin", pins.csn);
}
void transceiver_config_t::save() {
    Preferences pref;
    pref.begin("CC1101");
    pref.clear();
    pref.putUChar("type", this->type);
    putPins(pref, this->pins());
    pref.putFloat("frequency", this->frequency);  // float
    pref.putFloat("deviation", this->deviation);  // float
    pref.putFloat("rxBandwidth", this->rxBandwidth); // float
    pref.putBool("enabled", this->enabled);
    pref.putBool("radioInit", true);
    pref.putChar("txPower", this->txPower);
    pref.putChar("proto", static_cast<uint8_t>(this->proto));
    pref.putBool("noiseDetect", this->noiseDetection);

    pref.end();
   
    ESP_LOGI(TAG, "Save Radio Settings SCK:%u MISO:%u MOSI:%u CSN:%u RX:%u TX:%u", this->SCKPin, this->MISOPin, this->MOSIPin, this->CSNPin, this->RXPin, this->TXPin);
}
void transceiver_config_t::removeNVSKey(Preferences &pref, const char *key) {
  if(pref.isKey(key)) {
    ESP_LOGD(TAG, "Removing NVS Key: CC1101.%s", key);
    pref.remove(key);
  }
}
void transceiver_config_t::setDefaultPins() {
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    switch(ci.model) {
      case esp_chip_model_t::CHIP_ESP32S3:
        ESP_LOGD(TAG, "Setting S3 Transceiver Defaults...");
        this->TXPin = 15;
        this->RXPin = 14;
        this->MOSIPin = 11;
        this->MISOPin = 13;
        this->SCKPin = 12;
        this->CSNPin = 10;
        break;
      case esp_chip_model_t::CHIP_ESP32S2:
        this->TXPin = 15;
        this->RXPin = 14;
        this->MOSIPin = 35;
        this->MISOPin = 37;
        this->SCKPin = 36;
        this->CSNPin = 34;
        break;
      case esp_chip_model_t::CHIP_ESP32C3:
        // The framework's default SPI pins (variants/esp32c3).  12-17 hold the
        // SPI flash, and 2, 8 and 9 are strapping pins.
        this->TXPin = 10;
        this->RXPin = 3;
        this->MOSIPin = 6;
        this->MISOPin = 5;
        this->SCKPin = 4;
        this->CSNPin = 7;
        break;
#ifdef CONFIG_IDF_TARGET_ESP32C5
      case esp_chip_model_t::CHIP_ESP32C5:
        // The framework's default SPI pins (variants/esp32c5).  TX and RX take
        // 4 and 5, the LP UART's pins, which nothing here uses; 2, 3, 7 and
        // 25-28 are strapping pins and 11-22 hold UART0, USB and the flash.
        this->TXPin = 4;
        this->RXPin = 5;
        this->MOSIPin = 8;
        this->MISOPin = 9;
        this->SCKPin = 10;
        this->CSNPin = 6;
        break;
#endif
#ifdef CONFIG_IDF_TARGET_ESP32C6
      case esp_chip_model_t::CHIP_ESP32C6:
      // Pinout applicable for the ESP32-C6-WROOM-1 module (ESP32-C6-DevKitC-1-N4)
        this->TXPin = 10;
        this->RXPin = 10;
        this->MOSIPin = 7;
        this->MISOPin = 2;
        this->SCKPin = 6;
        this->CSNPin = 0;
        break;
#endif
#ifdef CONFIG_IDF_TARGET_ESP32P4
      case esp_chip_model_t::CHIP_ESP32P4:
        // The SPI pins of the framework's variant for Waveshare's ESP32-P4-ETH
        // (variants/waveshare_p4_poe_eth); TX and RX take 2 and 3, which that
        // board leaves free.  The C6's SDIO link holds 14-19 and 54, Ethernet
        // 28-31, 34, 35 and 49-52, and 34-38 are strapping pins.  46 is on LDO
        // channel 4, which the core turns on when a pin of it is used.
        this->TXPin = 2;
        this->RXPin = 3;
        this->MOSIPin = 32;
        this->MISOPin = 33;
        this->SCKPin = 27;
        this->CSNPin = 46;
        break;
#endif
      default:
        // RX was on 12, a strapping pin (issue #34).  A board that saved its
        // radio settings keeps its pins.  35 is input only, which RX is; 36
        // and 39 take false interrupts.
        this->TXPin = 13;
        this->RXPin = 35;
        this->MOSIPin = 23;
        this->MISOPin = 19;
        this->SCKPin = 18;
        this->CSNPin = 5;
        break;
    }
}
void transceiver_config_t::load() {
    Preferences pref;
    this->setDefaultPins();
    const radio_pins_t defaults = this->pins();
    pref.begin("CC1101");
    this->type = pref.getUChar("type", 56);
    this->TXPin = pref.getUChar("TXPin", this->TXPin);
    this->RXPin = pref.getUChar("RXPin", this->RXPin);
    this->SCKPin = pref.getUChar("SCKPin", this->SCKPin);
    this->MOSIPin = pref.getUChar("MOSIPin", this->MOSIPin);
    this->MISOPin = pref.getUChar("MISOPin", this->MISOPin);
    this->CSNPin = pref.getUChar("CSNPin", this->CSNPin);
    // Pins saved by a restore from another chip, before the restore checked
    // them (#140), never worked here: the radio gets this chip's defaults,
    // saved so the next boot finds them.
    const radio_pins_t choices[] = { this->pins(), defaults };
    radio_pin_problem_t problem;
    if(this->setUsablePins(choices, std::size(choices), problem) > 0) {
      ESP_LOGW(TAG, "Radio %s was on GPIO%u, which this chip can't use: the radio takes this chip's default pins", problem.name, problem.pin);
      reportIssue(issue_severity_t::warning, "The radio was on GPIO%u (%s), which this chip can't use: it now has the default pins", problem.pin, problem.name);
      putPins(pref, this->pins());
    }
    this->frequency = pref.getFloat("frequency", this->frequency);  // float
    this->deviation = pref.getFloat("deviation", this->deviation);  // float
    this->enabled = pref.getBool("enabled", this->enabled);
    this->txPower = pref.getChar("txPower", this->txPower);
    this->rxBandwidth = pref.getFloat("rxBandwidth", this->rxBandwidth);
    this->proto = static_cast<radio_proto>(pref.getChar("proto", static_cast<uint8_t>(this->proto)));
    this->noiseDetection = pref.getBool("noiseDetect", false);
    this->removeNVSKey(pref, "internalCCMode");
    this->removeNVSKey(pref, "modulationMode");
    this->removeNVSKey(pref, "channel");
    this->removeNVSKey(pref, "channelSpacing");
    this->removeNVSKey(pref, "dataRate");
    this->removeNVSKey(pref, "syncMode");
    this->removeNVSKey(pref, "syncWordHigh");
    this->removeNVSKey(pref, "syncWordLow");
    this->removeNVSKey(pref, "addrCheckMode");
    this->removeNVSKey(pref, "checkAddr");
    this->removeNVSKey(pref, "dataWhitening");
    this->removeNVSKey(pref, "pktFormat");
    this->removeNVSKey(pref, "pktLengthMode");
    this->removeNVSKey(pref, "pktLength");
    this->removeNVSKey(pref, "useCRC");
    this->removeNVSKey(pref, "autoFlushCRC");
    this->removeNVSKey(pref, "disableDCFilter");
    this->removeNVSKey(pref, "enableManchester");
    this->removeNVSKey(pref, "enableFEC");
    this->removeNVSKey(pref, "minPreambleBytes");
    this->removeNVSKey(pref, "pqtThreshold");
    this->removeNVSKey(pref, "appendStatus");
    pref.end();
    //this->printBuffer = somfy.transceiver.printBuffer;
}
void transceiver_config_t::applyBoardPins() {
  if(!BoardProfile::integratedRadio) return;
  this->SCKPin = BoardProfile::sck;
  this->MOSIPin = BoardProfile::mosi;
  this->MISOPin = BoardProfile::miso;
  this->CSNPin = BoardProfile::cs;
  this->TXPin = BoardProfile::tx;
  this->RXPin = BoardProfile::rx;
}
radio_pins_t transceiver_config_t::pins() const {
  radio_pins_t p;
  p.sck = this->SCKPin;
  p.csn = this->CSNPin;
  p.mosi = this->MOSIPin;
  p.miso = this->MISOPin;
  p.tx = this->TXPin;
  p.rx = this->RXPin;
  return p;
}
void transceiver_config_t::setPins(const radio_pins_t &p) {
  this->SCKPin = p.sck;
  this->CSNPin = p.csn;
  this->MOSIPin = p.mosi;
  this->MISOPin = p.miso;
  this->TXPin = p.tx;
  this->RXPin = p.rx;
}
bool transceiver_config_t::findUnusablePin(radio_pin_problem_t &problem) const {
  // A board with the radio on it has its pins fixed (applyBoardPins()).
  if(BoardProfile::integratedRadio) return false;
  return findUnusableRadioPin(this->pins(), chipPinUsable, problem);
}
uint8_t transceiver_config_t::setUsablePins(const radio_pins_t *choices, uint8_t count, radio_pin_problem_t &problem) {
  const uint8_t i = BoardProfile::integratedRadio ? 0 : firstUsableRadioPins(choices, count, chipPinUsable, problem);
  this->setPins(choices[i]);
  return i;
}

static void warnBootPin(const char *name, uint8_t pin) {
  const char *effect = bootPinEffect(pin);
  if(effect) ESP_LOGW(TAG, "Radio %s is on GPIO%u, a strapping pin the radio can drive at reset.  %s", name, pin, effect);
}
static void logReadings(const radio_readings_t &r, float frequency) {
  ESP_LOGW(TAG, "CC1101 PARTNUM=0x%02X VERSION=0x%02X IOCFG0=0x%02X IOCFG2=0x%02X PKTCTRL0=0x%02X MDMCFG2=0x%02X MCSM0=0x%02X FREND0=0x%02X PATABLE[1]=0x%02X (wrote 0x%02X) frequency requested=%.3f readback=%.3f MHz",
    r.partnum, r.version, r.iocfg0, r.iocfg2, r.pktctrl0, r.mdmcfg2, r.mcsm0, r.frend0, r.paOn, r.paSet, frequency, radioFrequencyMHz(r.freqWord));
}

// cpt_synchro_hw is updated by the RX interrupt and read here from the radio task.
static bool rxInProgress() { return *(volatile uint8_t *)&somfy_rx.cpt_synchro_hw != 0; }
// Gives a remote that is transmitting right now the time to finish.
static void waitForRxIdle() {
  for(uint32_t waited = 0; rxInProgress() && waited < TX_RX_IDLE_WAIT; waited += 5)
    vTaskDelay(pdMS_TO_TICKS(5));
}
void Transceiver::setFault(radio_fault_t fault) {
  this->config.radioInit = this->config.enabled && fault == radio_fault_t::none;
  this->_available = this->config.radioInit;
  this->_sends = this->config.enabled && radioSends(BoardProfile::integratedRadio, fault);
  this->_lastCheck = millis();
  const radio_fault_t before = this->_fault.exchange(fault);
  // The radio task may be asleep with nothing to wait for, as when the radio
  // was disabled: it works out again when to check or recover it.
  if(txTaskHandle && xTaskGetCurrentTaskHandle() != txTaskHandle) xTaskNotifyGive(txTaskHandle);
  if(fault == before) return;
  if(fault != radio_fault_t::none) {
    const char *text = radioFaultText(fault, BoardProfile::integratedRadio);
    ESP_LOGE(TAG, "%s", text);
    reportIssue(issue_severity_t::error, "%s", text);
  }
  else if(this->config.enabled) ESP_LOGW(TAG, "The radio works again");
}
radio_fault_t Transceiver::setupRadio() {
  const transceiver_config_t &cfg = this->config;
  this->disableReceive();
  if(!BoardProfile::prepareRadio()) return radio_fault_t::not_responding;
  ELECHOUSE_cc1101.clearFailed();
  //if(cfg.TXPin != cfg.RXPin)
  //  pinMode(cfg.TXPin, OUTPUT);
  //pinMode(cfg.RXPin, INPUT);
  // Essentially these call only preform the two functions above.
  if(cfg.TXPin == cfg.RXPin)
    ELECHOUSE_cc1101.setGDO0(cfg.TXPin);   // This pin may be shared.
  else
    ELECHOUSE_cc1101.setGDO(cfg.TXPin, cfg.RXPin); // GDO0, GDO2
  ESP_LOGD(TAG, "Setting SPI Pins SCK:%u MISO:%u MOSI:%u CSN:%u", cfg.SCKPin, cfg.MISOPin, cfg.MOSIPin, cfg.CSNPin);
  ELECHOUSE_cc1101.setSpiPin(cfg.SCKPin, cfg.MISOPin, cfg.MOSIPin, cfg.CSNPin);
  ESP_LOGD(TAG, "Radio Pins Configured!");
  writeRadioSettings(cfg.frequency, cfg.rxBandwidth, cfg.deviation, cfg.txPower);
  const radio_readings_t r = readRadio();
  const radio_fault_t fault = radioSetupFault(!ELECHOUSE_cc1101.failed(), r, cfg.frequency, BoardProfile::integratedRadio);
  if(fault != radio_fault_t::none) {
    if(fault != this->fault()) logReadings(r, cfg.frequency);
    return fault;
  }
  return this->startReceive();
}
void transceiver_config_t::apply() {
    // A transmission in flight stops after its current frame so the radio can
    // be reconfigured.  Queued frames are already encoded and go out with the
    // new settings.
    RadioLock lock(portMAX_DELAY, true);
    Transceiver &radio = somfy.transceiver;
    // Reconfiguring the radio ends a frequency scan so TX may resume.
    const bool wasScanning = rxmode == 3;
    radio.disableReceive();
    // The radio is published ready only after its register/RX checks succeed.
    radio._available = radio._sends = false;
    if(wasScanning) {
      radio.resumeTx(TX_SUSPEND_SCAN);
      scanEmitPending = true;
    }
    this->applyBoardPins();
    radioBitLength = this->type;
    if(!this->enabled) {
      if(this->radioInit) {
        ELECHOUSE_cc1101.clearFailed();
        ELECHOUSE_cc1101.setSidle();
      }
      radio.setFault(radio_fault_t::none);
      return;
    }
    // Checked before any pin is touched: a pin that holds the flash hangs the
    // chip, and a backup restored from another chip can hold one (#140).
    // While they're refused nothing transmits or receives on them.
    radio_pin_problem_t problem;
    if(this->findUnusablePin(problem)) {
      ESP_LOGE(TAG, "Radio %s is on GPIO%u, which this chip can't use for it: pick another pin", problem.name, problem.pin);
      radio.setFault(radio_fault_t::pins);
      return;
    }
    if(!BoardProfile::frequencyUsable(this->frequency)) {
      radio.setFault(radio_fault_t::frequency);
      return;
    }
    Preferences pref;
    pref.begin("CC1101");
    // radioInit is left false while the setup runs, so a boot that hangs in
    // it shows on the next one.  It gets a few more tries before the radio
    // stays off; saving the radio settings starts the count again.  Boot, a
    // save and the end of a frequency scan come through here, each a few
    // flash writes.  recover(), which runs on its own, leaves the flash alone.
    const radio_init_step_t step = radioInitStep(pref.getBool("radioInit", true), pref.getUChar("initHangs", 0), RADIO_INIT_TRIES);
    pref.putUChar("initHangs", step.hangs);
    if(step.init) pref.putBool("radioInit", false);
    pref.end();
    if(!step.init) {
      radio.setFault(radio_fault_t::hung);
      return;
    }
    if(step.hangs > 0) {
      ESP_LOGW(TAG, "The radio setup hung on the last boot, trying again (%u of %u)", step.hangs, RADIO_INIT_TRIES - 1);
      reportIssue(issue_severity_t::warning, "The radio setup hung on the last boot: check the radio's wiring");
    }
    ESP_LOGD(TAG, "Applying radio settings - Setting Data Pins RX:%u TX:%u", this->RXPin, this->TXPin);
    // The pins the CC1101 drives: at power-up GDO0 puts out a clock, GDO2
    // CHIP_RDYn, and SO follows CHIP_RDYn while CSN is low.  Once it is
    // set up, GDO2 puts out what it hears.  The web UI checks the same
    // (data-src/js/pins.js).
    warnBootPin("TX", this->TXPin);
    if(this->RXPin != this->TXPin) warnBootPin("RX", this->RXPin);
    warnBootPin("MISO", this->MISOPin);
    radio_fault_t fault = radio.setupRadio();
    for(uint8_t tries = 1; fault != radio_fault_t::none && tries < RADIO_SETUP_TRIES; tries++) {
      delay(RADIO_SETUP_PAUSE_MS);
      fault = radio.setupRadio();
    }
    radio._lastRecovery = millis();
    radio._recoveryAsked = false;
    radio._recoveryFailed = !radioSends(BoardProfile::integratedRadio, fault);
    radio.setFault(fault);
    if(fault == radio_fault_t::none) ESP_LOGI(TAG, "Successfully set up the radio");
    pref.begin("CC1101");
    pref.putBool("radioInit", true);
    pref.putUChar("initHangs", 0);
    pref.end();
    //somfy.transceiver.printBuffer = this->printBuffer;
}
radio_fault_t Transceiver::recover() {
  this->_lastRecovery = millis();
  this->_recoveryAsked = false;
  const radio_fault_t before = this->fault();
  {
    TxQueueLock qlock;
    this->sched.recovering(true, millis());
  }
  // Trying to transmit puts nothing on air: the TX pin is low, which is no
  // carrier.
  const radio_fault_t fault = radioRecover(BoardProfile::integratedRadio, before,
    [this]() { return this->setupRadio(); }, []() { delay(RADIO_SETUP_PAUSE_MS); },
    [this]() { return this->beginTransmit(); },
    [this]() { ELECHOUSE_cc1101.setSidle(); return this->startReceive(); });
  this->_recoveryFailed = !radioSends(BoardProfile::integratedRadio, fault);
  this->setFault(fault);
  // No fault was ever published, so this is all there is to see of it.
  if(before == radio_fault_t::none && fault == radio_fault_t::none)
    reportIssue(issue_severity_t::warning, "The radio stopped working and was set up again");
  TxQueueLock qlock;
  this->sched.recovering(false, millis());
  return fault;
}
bool Transceiver::mayTransmit() const {
  return radioMayTransmit(BoardProfile::integratedRadio, this->config.enabled, this->_sends);
}
uint32_t Transceiver::recoveryWait() {
  // Read before the clock: a save may set the radio up in between, and the time
  // since then must not come out negative.
  const uint32_t last = this->_lastRecovery;
  return radioRecoveryWait(this->fault(), this->_recoveryAsked, millis() - last);
}
void Transceiver::recoverIdle() {
  RadioLock lock;
  // A save may have set the radio up while this waited.
  if(!radioFaultRecoverable(this->fault())) return;
  // Not in the middle of an update or a frequency scan.  Both suspend TX
  // before they take the radio, so this can't miss one.
  if(this->txSuspended()) {
    this->_lastRecovery = millis();
    return;
  }
  this->recover();
}
uint32_t Transceiver::checkWait() {
  // Read before the clock, as in recoveryWait().
  const uint32_t last = this->_lastCheck;
  return radioCheckWait(this->config.enabled, this->fault(), millis() - last);
}
// jobInMs is how long until a delayed job is due.
void Transceiver::checkIdle(uint32_t jobInMs) {
  // Reading the registers doesn't end a reception, but setting the radio up
  // again would, so leave a frame the time to arrive.  A job goes first, a stop
  // above all: the check is still due after it.
  for(uint32_t waited = 0; rxInProgress() && waited < TX_RX_IDLE_WAIT; waited += 5)
    if(waited >= jobInMs || ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5)) != 0) return;
  RadioLock lock;
  // A save may have set the radio up while this waited.
  if(this->checkWait() != 0) return;
  this->_lastCheck = millis();
  // An update or a frequency scan has the radio, see recoverIdle().
  if(this->txSuspended() || rxmode != 1) return;
  radio_readings_t r;
  uint8_t state = 0;
  const radio_fault_t fault = radioCheckIdle([this, &r, &state]() {
    ELECHOUSE_cc1101.clearFailed();
    r = readRadio();
    state = readMarcState();
    return radioIdleFault(radioSetupFault(!ELECHOUSE_cc1101.failed(), r, this->config.frequency, BoardProfile::integratedRadio), state);
  });
  if(fault == radio_fault_t::none) return;
  ESP_LOGW(TAG, "The radio stopped while idle, MARCSTATE=0x%02X: setting it up again", state);
  logReadings(r, this->config.frequency);
  this->recover();
}
void Transceiver::emitRadioState() {
  const radio_fault_t fault = this->fault();
  const uint16_t state = static_cast<uint8_t>(fault) | (this->config.enabled ? 0x100 : 0) | (this->available() ? 0x200 : 0);
  if(state == this->_emittedState) return;
  this->_emittedState = state;
  protoSocket.radioState(this->config.enabled, this->available(), radioFaultText(fault, BoardProfile::integratedRadio));
}
bool Transceiver::begin() {
    if(!radioMutex) radioMutex = xSemaphoreCreateRecursiveMutex();
    if(!txQueueMutex) txQueueMutex = xSemaphoreCreateMutex();
    this->config.load();
    this->config.apply();
    rx_queue.init();
    this->startTxTask();
    return true;
}
void Transceiver::loop() {
  somfy_rx_t rx;
  somfy_tx_event_t evt;
  for(;;) {
    {
      TxQueueLock lock;
      if(!this->sched.popEvent(evt)) break;
    }
    if(evt.type == tx_event_t::dropped)
      ESP_LOGW(TAG, "Radio TX dropped %s for %d", translateSomfyCommand(evt.cmd).c_str(), evt.remoteAddress);
    else if(evt.type == tx_event_t::aborted)
      ESP_LOGW(TAG, "Radio TX cut short %s for %d", translateSomfyCommand(evt.cmd).c_str(), evt.remoteAddress);
    // Line the simulated shades up with what actually went on air.
    somfy.processTxEvent(evt);
    // A flush drops every waiting job at once.
    emitNewIssues();
  }
  if(scanEmitPending.exchange(false)) this->emitFrequencyScan();
  this->emitRadioState();
  if (noiseDetected && rxmode != 3 && this->config.noiseDetection) {
    if (millis() - noiseStart > 100) {
      gpio_intr_enable((gpio_num_t)interruptPin);
      noiseDetected = false;
      noiseStart = 0;
      noiseCount = 0;
    }
  }
  if(rxmode == 3 && millis() - scanStart > SCAN_MAX_MS) {
    ESP_LOGW(TAG, "Frequency scan timed out");
    this->endFrequencyScan();
  }
  if(rxmode == 3) {
    if(this->receive(&rx))
      this->processFrequencyScan(true);
    else
      this->processFrequencyScan(false);
  }
  else if (this->receive(&rx)) {
    for(uint8_t i = 0; i < SOMFY_MAX_REPEATERS; i++) {
      if(somfy.repeaters[i] == frame.remoteAddress) {
        tx_queue.push(rx.cpt_synchro_hw, rx.payload, rx.bit_length);
        // We do not want to process this frame until a full frame beat has passed.
        tx_queue.delay_time = millis() + TX_QUEUE_DELAY;
        ESP_LOGD(TAG, "Queued repeater frame...");
        break;
      }
    }
    somfy.processFrame(this->frame, false);
  }
  else {
    somfy.processWaitingFrame();
    // Check to see if there is anything in the buffer
    // Repeater frames are handed to the radio task like any other transmission.
    // One stays here until the radio has room for it rather than being lost
    // while the radio is busy.  While TX is suspended nothing goes out anyway.
    if(tx_queue.length > 0 && millis() > tx_queue.delay_time && somfy_rx.cpt_synchro_hw == 0 &&
      (this->txSuspended() || this->txHasRoom())) {
      somfy_tx_job_t job;
      job.repeater = true;
      tx_queue.peek(&job.tx);
      {
        somfy_tx_t &tx = job.tx;
        char frame_buf[128];
        int fpos = snprintf(frame_buf, sizeof(frame_buf), "Sending frame %d - %d-BIT [", tx.hwsync, tx.bit_length);
        for(uint8_t j = 0; j < 10; j++) {
          fpos += snprintf(frame_buf + fpos, sizeof(frame_buf) - fpos, "%d%s", tx.payload[j], j < 9 ? ", " : "");
        }
        snprintf(frame_buf + fpos, sizeof(frame_buf) - fpos, "]");
        ESP_LOGD(TAG, "%s", frame_buf);
      }
      // Drop the frame rather than keep retrying it while the radio cannot
      // send: a stale repeat must not go out when the radio comes back.
      if(repeaterFrameDropped(this->txSuspended(), this->mayTransmit()) || this->submitTx(job)) {
        somfy_tx_t sent;
        tx_queue.pop(&sent);
      }
      tx_queue.delay_time = millis() + TX_QUEUE_DELAY;
    }
  }
}
uint32_t Transceiver::submitTx(somfy_tx_job_t &job, bool priority, uint16_t delayMs) {
  if(!txTaskHandle) {
    ESP_LOGE(TAG, "Radio task not started, dropping transmission");
    return 0;
  }
  // Read published readiness without waiting behind a transmission. A queued
  // job checks it again under the radio lock immediately before sending.
  // Refusing here keeps the rolling code for a command that can't go out.  A
  // stop may wait for the radio instead.
  const radio_fault_t fault = this->fault();
  if(!radioTakesJob(BoardProfile::integratedRadio, this->config.enabled, this->_sends, fault, job.stopWaitMs != 0, this->_recoveryFailed)) {
    ESP_LOGW(TAG, "Radio TX refused: %s", fault == radio_fault_t::none ? "the radio is off" : radioFaultText(fault, BoardProfile::integratedRadio));
    // See about getting it back for the next one.
    if(radioFaultRecoverable(fault)) {
      this->_recoveryAsked = true;
      xTaskNotifyGive(txTaskHandle);
    }
    return 0;
  }
  uint32_t ticket;
  {
    TxQueueLock lock;
    ticket = this->sched.submit(job, priority, delayMs, millis());
  }
  // The radio task may be idle, or waiting on a delayed job this one is ahead of.
  if(ticket) xTaskNotifyGive(txTaskHandle);
  return ticket;
}
bool Transceiver::txSuspended() {
  TxQueueLock lock;
  return this->sched.suspended();
}
const char *Transceiver::refusalText() {
  return radioCommandRefusal(this->config.enabled, this->fault(), BoardProfile::integratedRadio, this->txSuspended());
}
bool Transceiver::txHasRoom() {
  // Without a radio task submitTx() fails straight away so there is no point waiting.
  if(!txTaskHandle) return true;
  TxQueueLock lock;
  return this->sched.hasRoom();
}
void Transceiver::suspendTx(uint8_t reason) {
  {
    // Suspends and flushes in one go so nothing is queued in between.
    TxQueueLock lock;
    this->sched.suspend(reason, millis());
  }
  if(txTaskHandle) xTaskNotifyGive(txTaskHandle);
}
void Transceiver::resumeTx(uint8_t reason) {
  TxQueueLock lock;
  this->sched.resume(reason);
}
bool Transceiver::transmitJob(somfy_tx_job_t &job) {
  somfy_tx_t &tx = job.tx;
  bool complete = true;
  TxPriorityBoost boost;
  this->sendFrame(tx.payload, tx.hwsync, tx.bit_length);
  for(uint8_t i = 0; i < job.repeats; i++) {
    bool keep;
    {
      TxQueueLock lock;
      keep = this->sched.keepSending(job.ticket);
    }
    // Stop early when flushed or when someone is waiting to reconfigure the
    // radio so they get it within a frame.
    if(!keep || txPreemptWaiters > 0) {
      complete = false;
      break;
    }
    // For each 80-bit frame we need to adjust the byte encoding for the
    // silence.
    if(tx.bit_length == 80) job.frame.encode80BitFrame(tx.payload, (uint8_t)(job.firstRepeat + i));
    this->sendFrame(tx.payload, tx.bit_length == 56 ? 7 : 6, tx.bit_length);
  }
  return complete;
}
void Transceiver::runJob(somfy_tx_job_t &job) {
  if(job.repeater) {
    // Don't step on a remote that is transmitting right now.
    waitForRxIdle();
  }
  {
    RadioLock lock;
    bool start;
    {
      // The queue may have been flushed while we waited, or a stop have waited
      // too long to set the radio up for it.
      TxQueueLock qlock;
      start = this->sched.mayStart(job.ticket);
    }
    // Before the job counts as started, so a radio that doesn't transmit drops
    // it and its shade stays where it is.
    const bool ready = start && this->prepareTransmit();
    {
      TxQueueLock qlock;
      if(start && !ready) this->sched.drop(job.ticket, millis());
      // Drops it when it was flushed, or is a stop that is too late.
      else start = this->sched.start(job.ticket, millis());
    }
    if(!ready) {
      // So the next command soon finds the radio working.
      if(start && radioFaultRecoverable(this->fault())) this->_recoveryAsked = true;
      return;
    }
    const bool complete = start && this->transmitJob(job);
    // One cut short was transmitting up to there all the same.
    const radio_fault_t fault = start ? this->sentFault() : radio_fault_t::none;
    // Not both: receiving again would publish over the fault.
    if(fault == radio_fault_t::none) this->endTransmit();
    else this->transmitFailed(job, fault);
    if(!start) return;
    // One the radio stopped during counts as cut short.  The shades keep the
    // move they started, since the motor may have heard the first frames, and
    // for the same reason it isn't sent again.  A favorite isn't kept: it takes
    // the whole long press.
    TxQueueLock qlock;
    this->sched.ended(job.ticket, radioJobComplete(complete, fault), millis());
  }
  // Give the motors a full frame beat between separate transmissions.
  vTaskDelay(pdMS_TO_TICKS(TX_QUEUE_DELAY));
}
void Transceiver::txTask(void *arg) {
  Transceiver *trans = static_cast<Transceiver *>(arg);
  somfy_tx_job_t job;
  for(;;) {
    uint32_t waitMs;
    bool haveJob;
    {
      TxQueueLock lock;
      haveJob = trans->sched.next(millis(), job, waitMs);
    }
    if(haveJob) trans->runJob(job);
    // submitTx() and suspendTx() wake us for a new job or a flush.
    else {
      // Nothing to send, so time to see about a radio that doesn't work.
      const uint32_t recoveryMs = trans->recoveryWait();
      if(recoveryMs == 0) {
        trans->recoverIdle();
        continue;
      }
      if(recoveryMs < waitMs) waitMs = recoveryMs;
      // Or to see whether one that should work still does.
      const uint32_t checkMs = trans->checkWait();
      if(checkMs == 0) {
        trans->checkIdle(waitMs);
        continue;
      }
      if(checkMs < waitMs) waitMs = checkMs;
      ulTaskNotifyTake(pdTRUE, waitMs == RADIO_WAIT_FOREVER ? portMAX_DELAY : pdMS_TO_TICKS(waitMs) + 1);
    }
  }
}
void Transceiver::startTxTask() {
  if(txTaskHandle) return;
#if CONFIG_FREERTOS_UNICORE
  xTaskCreate(Transceiver::txTask, "radio_tx", TX_TASK_STACK, this, TX_TASK_PRIORITY, &txTaskHandle);
#else
  // Run beside loop() so the network stack on the other core is never held up.
  xTaskCreatePinnedToCore(Transceiver::txTask, "radio_tx", TX_TASK_STACK, this, TX_TASK_PRIORITY, &txTaskHandle, ARDUINO_RUNNING_CORE);
#endif
  if(!txTaskHandle) {
    ESP_LOGE(TAG, "Unable to start radio TX task");
    reportIssue(issue_severity_t::error, "The radio task didn't start: no commands can be sent");
  }
}
somfy_frame_t& Transceiver::lastFrame() { return this->frame; }
bool Transceiver::prepareTransmit() {
  // A disabled generic radio: sendFrame() sends nothing, as before.
  if(!this->config.enabled) return this->mayTransmit();
  const radio_fault_t fault = radioPrepareTransmit(BoardProfile::integratedRadio, this->fault(),
    [this]() { return this->beginTransmit(); },
    [this]() {
      ESP_LOGW(TAG, "Setting the radio up again");
      return this->recover();
    });
  // A radio that only didn't receive keeps that fault until it does.
  if(fault == radio_fault_t::none) return true;
  this->disableReceive();
  this->_recoveryFailed = true;
  this->setFault(fault);
  return false;
}
void Transceiver::leaveTransmit() {
  ELECHOUSE_cc1101.setSidle();
  // Where RX is on the same pin, the CC1101 may drive it again.
  if(this->config.TXPin == this->config.RXPin) pinMode(this->config.TXPin, INPUT);
}
radio_fault_t Transceiver::beginTransmit() {
  this->disableReceive();
  ELECHOUSE_cc1101.clearFailed();
  // A CC1101 that was reset (a dip in its supply) still goes to TX, where it
  // sends nothing a motor hears, so its registers are checked first.  And
  // before the TX pin is driven: where RX is on the same pin, the CC1101 drives
  // it until it transmits.
  const radio_readings_t r = readRadio();
  const radio_fault_t fault = radioSetupFault(!ELECHOUSE_cc1101.failed(), r, this->config.frequency, BoardProfile::integratedRadio);
  if(fault != radio_fault_t::none) {
    if(this->_sends) {
      ESP_LOGW(TAG, "%s", radioFaultText(fault, BoardProfile::integratedRadio));
      logReadings(r, this->config.frequency);
    }
    return fault;
  }
  pinMode(this->config.TXPin, OUTPUT);
  digitalWrite(this->config.TXPin, 0);
  ELECHOUSE_cc1101.SetTx();
  const uint8_t state = radioWaitForState(RADIO_MARCSTATE_TX, RADIO_TX_WAIT_US, readMarcState, micros, []() { delayMicroseconds(100); });
  if(radioIsTransmitting(state)) return radio_fault_t::none;
  if(this->_sends) ESP_LOGW(TAG, "CC1101 MARCSTATE=0x%02X, not TX", state);
  const bool answers = !ELECHOUSE_cc1101.failed();
  this->leaveTransmit();
  return answers ? radio_fault_t::transmit : radio_fault_t::not_responding;
}
radio_fault_t Transceiver::sentFault() {
  // A disabled generic radio sent nothing and is left alone.
  if(!this->_sends) return radio_fault_t::none;
  uint8_t state = 0;
  return radioSentFault(
    [&state]() {
      ELECHOUSE_cc1101.clearFailed();
      state = readMarcState();
      return !ELECHOUSE_cc1101.failed() && radioIsTransmitting(state);
    },
    [this, &state]() {
      ESP_LOGW(TAG, "CC1101 MARCSTATE=0x%02X after sending, not TX", state);
      const radio_readings_t r = readRadio();
      logReadings(r, this->config.frequency);
      return radioSetupFault(!ELECHOUSE_cc1101.failed(), r, this->config.frequency, BoardProfile::integratedRadio);
    });
}
void Transceiver::transmitFailed(const somfy_tx_job_t &job, radio_fault_t fault) {
  ESP_LOGE(TAG, "The radio stopped while it sent %s: it may not have been heard",
    job.repeater ? "a repeated frame" : translateSomfyCommand(job.frame.cmd).c_str());
  this->leaveTransmit();
  this->setFault(fault);
  // The next job sets the radio up first, or the radio task does when none is
  // waiting.
  this->_recoveryAsked = true;
}
void Transceiver::endTransmit() {
    if(this->_sends) {
      ELECHOUSE_cc1101.setSidle();
      //delay(100);
      this->enableReceive();
    }
}
