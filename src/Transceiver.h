#ifndef TRANSCEIVER_H
#define TRANSCEIVER_H
#include <Arduino.h>
#include <atomic>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "SomfyFrame.h"
#include "TxBuffer.h"
#include "RadioScheduler.h"
#include "PulseDecoder.h"
#include "BoardProfile.h"
#include "RadioReadiness.h"

// The CC1101 radio: receive decoding, the radio task that transmits radio
// jobs, the frequency scan and the radio config.

#define MAX_RX_BUFFER 3
// A simple FIFO queue to hold rx buffers.  We are using
// a byte index to make it so we don't have to reorganize
// the storage each time we push or pop.
struct somfy_rx_queue_t {
  void init();
  uint8_t length = 0;
  uint8_t index[MAX_RX_BUFFER];
  somfy_rx_t items[MAX_RX_BUFFER];
  void push(somfy_rx_t *rx);
  bool pop(somfy_rx_t *rx);
};
struct transceiver_config_t {
    bool printBuffer = false;
    bool enabled = BoardProfile::integratedRadio;
    uint8_t type = 56;                // 56 or 80 bit protocol.
    radio_proto proto = radio_proto::RTS;
    uint8_t SCKPin = 18;
    uint8_t TXPin = 13;
    uint8_t RXPin = 35;
    uint8_t MOSIPin = 23;
    uint8_t MISOPin = 19;
    uint8_t CSNPin = 5;
    bool radioInit = false;
    float frequency = 433.42;         // Basic frequency
    float deviation = 47.60;          // Set the Frequency deviation in kHz. Value from 1.58 to 380.85. Default is 47.60 kHz.
    float rxBandwidth = 99.97;        // Receive bandwidth in kHz.  Value from 58.03 to 812.50.  Default is 99.97kHz.
    int8_t txPower = 10;              // Transmission power {-30, -20, -15, -10, -6, 0, 5, 7, 10, 11, 12}.  Default is 12.
    bool noiseDetection = false;      // Disable RX interrupt when RF noise is detected (>100 pulses/10s)
    void fromJSON(JsonObject& obj);
    void save();
    void load();
    void apply();
    void applyBoardPins();
    // The pins this chip's radio is on until they are changed.
    void setDefaultPins();
    radio_pins_t pins() const;
    void setPins(const radio_pins_t &pins);
    // True, with the pin in `problem`, when this chip can't use one of the
    // radio's pins: one it doesn't have, or one that holds the flash.
    bool findUnusablePin(radio_pin_problem_t &problem) const;
    // Takes the first of `choices` whose pins this chip can use, see
    // firstUsableRadioPins(), and returns its index.
    uint8_t setUsablePins(const radio_pins_t *choices, uint8_t count, radio_pin_problem_t &problem);
    // Removes a key no longer used from the open CC1101 namespace.
    void removeNVSKey(Preferences &pref, const char *key);
};
class Transceiver {
  private:
    friend struct transceiver_config_t;
    // Published under the radio lock; queue producers never wait on SPI.
    // False while apply() refused the radio's pins (#140): nothing may then
    // touch them.
    std::atomic<bool> _available{false};
    // Whether an enabled radio is set up and sends, which one that only
    // doesn't receive may, see radioSends().
    std::atomic<bool> _sends{false};
    std::atomic<radio_fault_t> _fault{radio_fault_t::none};
    // A command was refused or dropped because of the fault, so set the radio
    // up soon.
    std::atomic<bool> _recoveryAsked{false};
    // The last time the radio was set up it didn't end up sending.
    std::atomic<bool> _recoveryFailed{false};
    // millis().  Written under the radio lock, the radio task reads it without.
    std::atomic<uint32_t> _lastRecovery{0};
    // The same, for when the radio was last set up, used or checked.
    std::atomic<uint32_t> _lastCheck{0};
    uint16_t _emittedState = 0xFFFF; // what radioState last told the clients
    static void handleReceive();
    static void txTask(void *arg);
    bool _received = false;
    somfy_frame_t frame;
    // Only touched under the TX queue lock.
    RadioScheduler sched;
    void startTxTask();
    // Called with the radio lock held: the next five, leaveTransmit(),
    // transmitJob(), sentFault(), transmitFailed() and beginTransmit().

    // Publishes what the radio's setup or a transmission found, and logs it
    // when it changed.
    void setFault(radio_fault_t fault);
    // Writes the settings to the CC1101, reads them back and starts
    // receiving.  Publishes nothing.
    radio_fault_t setupRadio();
    // none when the radio is receiving.
    radio_fault_t startReceive();
    // Sets a radio with a fault, or one that lost its settings, up again.
    // Publishes and returns the fault it is left with.
    radio_fault_t recover();
    // Has the radio transmit, after setting it up again when it has to.  False
    // when it doesn't, and nothing may be sent.
    bool prepareTransmit();
    // The radio task's turn to recover the radio, and how long until then.
    void recoverIdle();
    uint32_t recoveryWait();
    // The radio task's turn to check a radio that has nothing to send, and how
    // long until then.
    void checkIdle(uint32_t jobInMs);
    uint32_t checkWait();
    bool mayTransmit() const;
    // Takes the radio out of TX.
    void leaveTransmit();
    // Tells the clients when the radio's state changed.  loop() only.
    void emitRadioState();
    bool transmitJob(somfy_tx_job_t &job);
    // none when the radio was transmitting to the end of the job just sent.
    radio_fault_t sentFault();
    // Publishes that it wasn't and has the radio set up again soon.
    void transmitFailed(const somfy_tx_job_t &job, radio_fault_t fault);
    // Sends a job taken off the queue and leaves a frame beat after it.
    void runJob(somfy_tx_job_t &job);
  public:
    transceiver_config_t config;
    // Whether the radio is enabled, set up and working, receiving included.
    bool available() const { return _available.load(); }
    // Why it isn't, none when it is or is disabled.
    radio_fault_t fault() const { return _fault.load(); }
    bool printBuffer = false;
    bool fromJSON(JsonObject& obj);
    // Swaps in, saves and applies the config.
    void setConfig(const transceiver_config_t &cfg);
    bool begin();
    void loop();
    bool end();
    bool receive(somfy_rx_t *rx);
    void clearReceived();
    void enableReceive();
    void disableReceive();
    somfy_frame_t& lastFrame();
    void sendFrame(byte *frame, uint8_t sync, uint8_t bitLength = 56);
    // Hands a job to the radio task, see RadioScheduler::submit().  Returns its
    // ticket, 0 when the radio can't take it.  Safe from any task.
    uint32_t submitTx(somfy_tx_job_t &job, bool priority = false, uint16_t delayMs = 0);
    void suspendTx(uint8_t reason);
    void resumeTx(uint8_t reason);
    bool txSuspended();
    bool txHasRoom();
    // Why submitTx() just refused a job, nullptr when the radio's state is no
    // reason (any more).  Safe from any task.
    const char *refusalText();
    // none when the radio is transmitting.
    radio_fault_t beginTransmit();
    void endTransmit();
    void emitFrame(somfy_frame_t *frame, somfy_rx_t *rx = nullptr);
    // False when the radio isn't available, and no scan runs then.
    bool beginFrequencyScan();
    void endFrequencyScan();
    void processFrequencyScan(bool received = false);
    void emitFrequencyScan();
    bool usesPin(uint8_t pin);
};
// Bit length the radio was last set up for.  A frame sent without one
// gets it.
extern uint8_t radioBitLength;
// Whether this chip has the pin, can drive it when `output`, and didn't
// reserve it for the flash or PSRAM.
bool chipPinUsable(uint8_t pin, bool output);
#endif
