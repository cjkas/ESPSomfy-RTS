// The pins the device offers and the radio pins that can stop the board
// booting (data-src/js/pins.js), from the header the device sends.
const test = require('node:test');
const assert = require('node:assert/strict');
const { DevicePins } = require('../../data-src/js/pins.js');
const { sync } = require('./helpers.js');

const range = (from, to) => Array.from({ length: to - from + 1 }, (_, i) => from + i);
// What src/PinOffer.h and src/BootPins.h send for each chip.
const HEADERS = {
    // The original ESP32: no flash pins (6-11), no 20, 24 or 28-31, 34-39 input only.
    esp32: {
        inputPins: range(0, 39).filter((p) => !(p >= 6 && p <= 11) && ![20, 24, 28, 29, 30, 31].includes(p)).join(','),
        outputPins: range(0, 33).filter((p) => !(p >= 6 && p <= 11) && ![20, 24, 28, 29, 30, 31].includes(p)).join(','),
        bootPins: '0:d,2:h,12:f'
    },
    // The C3: flash on 12-17, GPIO11 avoided, USB on 18 and 19 and UART0 on 20 and 21.
    c3: {
        inputPins: range(0, 10).concat([21]).join(','),
        outputPins: range(0, 10).concat([18, 19, 20]).join(','),
        bootPins: '8:l,9:d'
    },
    c6: { inputPins: range(0, 23).join(','), outputPins: range(0, 23).join(','), bootPins: '8:l,9:d' },
    // Part of the P4's: 35 is a strapping pin it avoids.
    p4: { inputPins: '2,3,27,32,33,46', outputPins: '2,3,27,32,33,46', bootPins: '35:d' }
};
// transceiver_config_t::load()'s defaults for the original ESP32.
const esp32Defaults = { SCKPin: 18, CSNPin: 5, MOSIPin: 23, MISOPin: 19, TXPin: 13, RXPin: 35 };
const pins = (chip) => new DevicePins(HEADERS[chip]);

test('the lists are parsed', () => {
    assert.deepEqual(DevicePins.parseList('0,1,21'), [0, 1, 21]);
    assert.deepEqual(DevicePins.parseList(''), []);
    assert.deepEqual(DevicePins.parseList(undefined), []);
    assert.deepEqual(DevicePins.parseBoot('0:d,12:f'), { 0: 'd', 12: 'f' });
    assert.deepEqual(DevicePins.parseBoot(0), {});
});

test('the C3 offers what its selects offered before (issue #140)', () => {
    const c3 = pins('c3');
    // SCK, CSN and MOSI must be both.
    assert.deepEqual(c3.offered('inout'), range(0, 10));
    // MISO and RX.
    assert.deepEqual(c3.offered('input'), range(0, 10).concat([21]));
    // TX and the GPIO motors.
    assert.deepEqual(c3.offered('out'), range(0, 10).concat([18, 19, 20]));
});

test('the ESP32 never offers its flash pins, and 34-39 only for inputs', () => {
    const esp32 = pins('esp32');
    for (const type of ['inout', 'input', 'out']) {
        for (const p of [6, 7, 8, 9, 10, 11, 20, 24]) assert.ok(!esp32.offered(type).includes(p), `${type} ${p}`);
    }
    assert.ok(esp32.offered('input').includes(35));
    assert.ok(!esp32.offered('out').includes(35));
    assert.ok(!esp32.offered('inout').includes(35));
});

test('firmware that sends no pins gets the original ESP32 pins and no warnings', () => {
    const old = new DevicePins({ chipModel: 'c3' });
    assert.equal(old.fromDevice, false);
    // As the ESP32 header would send them.
    const esp32 = pins('esp32');
    for (const type of ['inout', 'input', 'out']) assert.deepEqual(old.offered(type), esp32.offered(type), type);
    assert.deepEqual(old.radioWarnings(Object.assign({}, esp32Defaults, { RXPin: 12 })), []);
    assert.deepEqual(new DevicePins(undefined).offered('input'), esp32.offered('input'));
});

test('the recorded S3 header offers its pins and has its strapping pins', () => {
    const header = sync.map((f) => f.d && f.d.h).find((h) => h);
    const s3 = new DevicePins({ inputPins: header.gi, outputPins: header.go, bootPins: header.gb });
    assert.ok(s3.fromDevice);
    assert.ok(!s3.offered('out').includes(19));
    assert.ok(s3.offered('inout').includes(12));
    assert.equal(s3.radioWarnings({ SCKPin: 12, CSNPin: 10, MOSIPin: 11, MISOPin: 13, TXPin: 45, RXPin: 14 }).length, 1);
});

test('the original ESP32 defaults are safe', () => {
    assert.deepEqual(pins('esp32').radioWarnings(esp32Defaults), []);
});

test('RX on GPIO12 warns of the flash voltage on the original ESP32', () => {
    // Issue #34.
    const warnings = pins('esp32').radioWarnings(Object.assign({}, esp32Defaults, { RXPin: 12 }));
    assert.equal(warnings.length, 1);
    assert.match(warnings[0], /^RX is on GPIO-12/);
    assert.match(warnings[0], /1\.8 V/);
});

test('TX on GPIO2 warns of flashing over USB on the original ESP32', () => {
    // The WT32-ETH01 wiring in the wiki.
    const warnings = pins('esp32').radioWarnings(Object.assign({}, esp32Defaults, { TXPin: 2 }));
    assert.equal(warnings.length, 1);
    assert.match(warnings[0], /^TX is on GPIO-2, .*Held high, it stops flashing over USB, so disconnect it to flash\.$/);
});

test('GPIO8 held low blocks flashing on the C3 and C6', () => {
    const config = { SCKPin: 4, CSNPin: 7, MOSIPin: 6, MISOPin: 5, TXPin: 10, RXPin: 8 };
    for (const chip of ['c3', 'c6']) {
        const warnings = pins(chip).radioWarnings(config);
        assert.equal(warnings.length, 1);
        assert.match(warnings[0], /^RX is on GPIO-8, .*Held low, it stops flashing over USB/);
    }
});

test('MISO and TX warn, the pins the radio only reads do not', () => {
    const config = { SCKPin: 4, CSNPin: 0, MOSIPin: 1, MISOPin: 9, TXPin: 10, RXPin: 3 };
    assert.deepEqual(pins('c3').radioWarnings(config).map((w) => w.split(' ')[0]), ['MISO']);
    assert.deepEqual(pins('c6').radioWarnings(Object.assign({}, config, { MISOPin: 2, TXPin: 9, RXPin: 9 })).map((w) => w.split(' ')[0]),
        ['TX']);
});

test('a shared RX and TX pin warns once', () => {
    // GPIO9 is offered on the C3, and a strapping pin.
    const c3 = { SCKPin: 4, CSNPin: 7, MOSIPin: 6, MISOPin: 5, TXPin: 9, RXPin: 9 };
    assert.ok(pins('c3').offered('out').includes(9));
    assert.equal(pins('c3').radioWarnings(c3).length, 1);
});

test('the P4 warns of its strapping pin even though it no longer offers it', () => {
    // A config saved before the device sent its pins.
    const p4 = { SCKPin: 27, CSNPin: 46, MOSIPin: 32, MISOPin: 33, TXPin: 2, RXPin: 35 };
    assert.ok(!pins('p4').offered('input').includes(35));
    assert.equal(pins('p4').radioWarnings(p4).length, 1);
});
