// The pins the device offers for its pin selects, and the strapping pins the
// radio shouldn't drive, as the header sends them (inputPins, outputPins and
// bootPins, worked out by src/PinOffer.h and src/BootPins.h).  A radio that
// drives a strapping pin at reset stops the board booting until EN is pressed
// (issue #34), or esptool from connecting.
// The minify step joins this file into index.js; Node loads it on its own for
// the tests (test/js).
class DevicePins {
    constructor(header) {
        const h = header || {};
        // Firmware from before these fields gets the original ESP32's pins
        // and no warnings.
        this.fromDevice = typeof h.inputPins === 'string' && h.inputPins.length > 0;
        this.inputs = this.fromDevice ? DevicePins.parseList(h.inputPins) : DevicePins.ESP32_INPUTS;
        this.outputs = this.fromDevice ? DevicePins.parseList(h.outputPins) : DevicePins.ESP32_OUTPUTS;
        this.boot = DevicePins.parseBoot(h.bootPins);
    }
    // "0,1,4" as [0, 1, 4].
    static parseList(text) {
        if (typeof text !== 'string' || text.length === 0) return [];
        return text.split(',').map((p) => parseInt(p, 10)).filter((p) => !isNaN(p));
    }
    // "0:d,12:f" as { 0: 'd', 12: 'f' }.
    static parseBoot(text) {
        const boot = {};
        if (typeof text !== 'string' || text.length === 0) return boot;
        for (const item of text.split(',')) {
            const [pin, code] = item.split(':');
            const p = parseInt(pin, 10);
            if (!isNaN(p) && code) boot[p] = code;
        }
        return boot;
    }
    // The pins a select offers, in order: 'input', 'out', or 'inout' for a
    // pin that must be both.
    offered(type) {
        const wantIn = type.includes('in');
        const wantOut = type.includes('out');
        const all = new Set(this.inputs.concat(this.outputs));
        return Array.from(all).sort((a, b) => a - b)
            .filter((p) => (!wantIn || this.inputs.includes(p)) && (!wantOut || this.outputs.includes(p)));
    }
    // A warning for each of the radio config's pins that can stop the board
    // booting or being flashed.
    radioWarnings(config) {
        const warnings = [];
        for (const [field, name] of DevicePins.RADIO_PINS) {
            const pin = config[field];
            if (field === 'RXPin' && pin === config.TXPin) continue;
            const effect = DevicePins.EFFECTS[this.boot[pin]];
            if (effect) warnings.push(`${name} is on GPIO-${pin}, a strapping pin the radio can drive at reset.  ${effect}`);
        }
        return warnings;
    }
}
// The original ESP32's pins, for firmware that doesn't send them: no flash
// (6-11), no 20, 24 or 28-31, and 34-39 input only.
DevicePins.ESP32_INPUTS = Array.from({ length: 40 }, (_, i) => i)
    .filter((p) => !(p >= 6 && p <= 11) && ![20, 24, 28, 29, 30, 31].includes(p));
DevicePins.ESP32_OUTPUTS = DevicePins.ESP32_INPUTS.filter((p) => p < 34);
// By the codes in src/BootPins.h.
DevicePins.EFFECTS = {
    d: 'Held low, it starts the download mode instead of the firmware: move it to another pin.',
    f: 'Held high, it powers the flash at 1.8 V and the board bootloops: move it to another pin.',
    h: 'Held high, it stops flashing over USB, so disconnect it to flash.',
    l: 'Held low, it stops flashing over USB, so disconnect it to flash.'
};
// The radio pins the CC1101 drives: at power-up GDO0 puts out a clock, GDO2
// CHIP_RDYn, and SO follows CHIP_RDYn while CSN is low.  Once it is set up,
// GDO2 puts out what it hears.  transceiver_config_t::apply() warns of the same.
DevicePins.RADIO_PINS = [['TXPin', 'TX'], ['RXPin', 'RX'], ['MISOPin', 'MISO']];
if (typeof module !== 'undefined' && module.exports) module.exports = { DevicePins };
