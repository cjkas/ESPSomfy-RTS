// What the web UI's panels bind (data-src/js/views.js), from protocol 2's
// shapes.
const test = require('node:test');
const assert = require('node:assert/strict');
const { ProtoViews, LinkFrames, RadioBanner, CommandErrors } = require('../../data-src/js/views.js');
const { ProtoModel } = require('../../data-src/js/model.js');
const { recordedSchema, deviceSections } = require('./helpers.js');

const schema = recordedSchema();
function synced() {
    const model = new ProtoModel(schema);
    model.beginSync();
    for (const d of deviceSections(schema)) model.applySync(d);
    model.endSync();
    return model;
}

test('a settings section has every field, defaults where the device left them out', () => {
    // ssdpBroadcast off and no NTP server are at their defaults, so not sent.
    assert.deepEqual(ProtoViews.settings(schema, 'general', { hostname: 'Somfy' }),
        { hostname: 'Somfy', ssdpBroadcast: false, ntpServer: '', posixZone: '' });
    assert.deepEqual(ProtoViews.settings(schema, 'security', {}), { securityType: 0, username: '', hasPassword: false, hasPin: false });
});

test('the settings sections are what the device sends', () => {
    for (const section of Object.keys(ProtoViews.SETTINGS))
        for (const name of ProtoViews.SETTINGS[section]) assert.ok(schema.keys[name], `${section}.${name}`);
});

test('a group shows its shades whole', () => {
    const m = synced();
    const group = m.groupList()[0];
    const view = ProtoViews.group(m, group);
    assert.equal(view.linkedShades.length, group.linkedShades.length);
    assert.equal(view.linkedShades[0].name, m.shades.get(group.linkedShades[0]).name);
    // The model's item is left as it is.
    assert.equal(typeof group.linkedShades[0], 'number');
    // A shade the model hasn't got yet still shows.
    assert.equal(ProtoViews.group(m, Object.assign({}, group, { linkedShades: [250] })).linkedShades[0].shadeId, 250);
    assert.equal(ProtoViews.group(m, undefined), undefined);
});

test('a frame and a scan under the names the UI reads', () => {
    const f = ProtoViews.frame(schema, { remoteAddress: 5, lastRollingCode: 9, command: 'Up', rssi: -60, valid: true, pulses: [1, 2] });
    assert.equal(f.address, 5);
    assert.equal(f.rcode, 9);
    assert.equal(f.encKey, 0);
    assert.deepEqual(f.pulses, [1, 2]);
    assert.equal(f.stepSize, undefined);
    const s = ProtoViews.scan(schema, { scanning: true, testFreq: 433.1, testRssi: -80 });
    assert.deepEqual(s, { scanning: true, testFreq: 433.1, testRSSI: -80, frequency: 0, RSSI: 0 });
});

test('the network section as the panel binds it', () => {
    const v = ProtoViews.network(schema, { connMode: 1, ssid: 'home', hasPassphrase: true, dhcp: true, PWRPin: -1 });
    assert.equal(v.connType, 1);
    assert.equal(v.hasEthernet, false);
    assert.deepEqual(v.wifi, { ssid: 'home', hasPassphrase: true, roaming: false, hidden: false });
    assert.equal(v.ethernet.PWRPin, -1);
    assert.deepEqual(v.ip, { dhcp: true, ip: '', gateway: '', subnet: '', dns1: '', dns2: '' });
});

test('the radio section as the panel binds it, and back', () => {
    const config = ProtoViews.radio(schema, { bitLength: 80, frequency: 433.42, enabled: true, radioInit: true });
    assert.equal(config.type, 80);
    assert.equal(config.bitLength, undefined);
    assert.equal(config.TXPin, 0);
    const save = ProtoViews.radioSave(config);
    assert.equal(save.section, 'radio');
    assert.equal(save.bitLength, 80);
    assert.equal(save.frequency, 433.42);
    // Only shown, never saved.
    assert.equal('radioInit' in save, false);
    assert.equal('radioError' in save, false);
    assert.equal('fixedPins' in save, false);
    assert.equal('type' in save, false);
});

test('the radio banner says why the radio does not work', () => {
    const why = 'The radio did not keep its settings';
    assert.equal(ProtoViews.radioError(ProtoViews.radio(schema, { enabled: true, radioError: why })), why);
    // A device that doesn't say why.
    assert.equal(ProtoViews.radioError({ enabled: true, radioInit: false }), 'Radio Not Initialized');
});

test('a radio that only does not receive has a banner, though it sends', () => {
    const why = 'The radio does not switch to receiving: commands are still sent, but remotes are not heard';
    assert.equal(ProtoViews.radioError(ProtoViews.radio(schema, { enabled: true, radioError: why })), why);
});

test('a radio that works or is turned off has no banner', () => {
    assert.equal(ProtoViews.radioError(ProtoViews.radio(schema, { enabled: true, radioInit: true })), '');
    assert.equal(ProtoViews.radioError(ProtoViews.radio(schema, {})), '');
});

test('a radioState event clears the banner once the radio works again', () => {
    const seen = (d) => ProtoViews.radioError(schema.fill(Object.assign({}, d), ['enabled', 'radioInit', 'radioError']));
    assert.equal(seen({ enabled: true, radioError: 'x' }), 'x');
    assert.equal(seen({ enabled: true, radioInit: true }), '');
});

function fakeDocument() {
    const els = {};
    for (const id of ProtoViews.RADIO_PIN_SELECTS) els[id] = { disabled: false };
    els[ProtoViews.RADIO_PINS_NOTE] = { style: { display: 'none' } };
    return { els, getElementById: (id) => els[id] || null };
}

test('the radio pins are fixed only where the device says so', () => {
    assert.equal(ProtoViews.radio(schema, { bitLength: 80 }).fixedPins, false);
    assert.equal(ProtoViews.radio(schema, { bitLength: 80, fixedPins: true }).fixedPins, true);

    const fixed = fakeDocument();
    ProtoViews.showRadioPins(fixed, ProtoViews.radio(schema, { fixedPins: true }).fixedPins);
    assert.equal(ProtoViews.RADIO_PIN_SELECTS.length, 6);
    for (const id of ProtoViews.RADIO_PIN_SELECTS) assert.equal(fixed.els[id].disabled, true, id);
    assert.equal(fixed.els[ProtoViews.RADIO_PINS_NOTE].style.display, '');

    // Without the flag they are editable, and a page that was fixed becomes editable again.
    const free = fakeDocument();
    ProtoViews.showRadioPins(free, true);
    ProtoViews.showRadioPins(free, ProtoViews.radio(schema, {}).fixedPins);
    for (const id of ProtoViews.RADIO_PIN_SELECTS) assert.equal(free.els[id].disabled, false, id);
    assert.equal(free.els[ProtoViews.RADIO_PINS_NOTE].style.display, 'none');
});

test('every pin select and the note are in the page', () => {
    const html = require('node:fs').readFileSync(require('node:path').join(__dirname, '../../data-src/index.html'), 'utf8');
    for (const id of ProtoViews.RADIO_PIN_SELECTS.concat(ProtoViews.RADIO_PINS_NOTE)) assert.ok(html.includes(`id="${id}"`), id);
});

test('an op refusal for the error box, with a shade validation code', () => {
    assert.deepEqual(ProtoViews.opError('saveShade', { code: 'badRequest', desc: 'Pin in use', data: { validation: -10 } }),
        { htmlError: 'badRequest', service: 'saveShade', desc: 'Pin in use', code: -10 });
    assert.deepEqual(ProtoViews.opError('reboot', { code: 'closed', desc: 'The connection closed' }),
        { htmlError: 'closed', service: 'reboot', desc: 'The connection closed' });
});

test('the radio banner stays up long enough to read', () => {
    const banner = new RadioBanner();
    assert.deepEqual(banner.update('', 1000), { text: '', wait: 0 });
    assert.deepEqual(banner.update('Lost its settings', 2000), { text: 'Lost its settings', wait: 0 });
    // Works again 150 ms later.
    assert.deepEqual(banner.update('', 2150), { text: 'Lost its settings', wait: 4850 });
    assert.deepEqual(banner.update('', 7000), { text: '', wait: 0 });
    // Up for long enough already: gone at once.
    banner.update('Not responding', 10000);
    assert.deepEqual(banner.update('', 40000), { text: '', wait: 0 });
});
test('another radio fault takes the banner over, the same one again keeps it up', () => {
    const banner = new RadioBanner();
    banner.update('Lost its settings', 0);
    assert.equal(banner.update('', 100).wait, 4900);
    banner.update('Lost its settings', 3000);
    assert.equal(banner.update('', 3100).wait, 4900);
    assert.deepEqual(banner.update('Not responding', 3200), { text: 'Not responding', wait: 0 });
    assert.deepEqual(banner.update('', 3300), { text: 'Not responding', wait: 4900 });
});

// Error boxes as the UI's: closed from outside by removing the element.
function boxes() {
    const shown = [];
    const errors = new CommandErrors((err) => {
        const box = { desc: err.desc, isConnected: true, remove() { this.isConnected = false; } };
        shown.push(box);
        return box;
    });
    return { shown, errors, open: () => shown.filter((b) => b.isConnected).map((b) => b.desc) };
}
test('a refused command is shown when its caller has no callback', () => {
    const { errors, open } = boxes();
    errors.callback(undefined)(null, {});
    assert.deepEqual(open(), []);
    errors.callback(undefined)({ desc: 'The radio is paused' }, null);
    assert.deepEqual(open(), ['The radio is paused']);
});
test('a caller with a callback gets the error itself, and nothing is shown', () => {
    const { errors, open } = boxes();
    const got = [];
    const cb = (err) => got.push(err.desc);
    assert.equal(errors.callback(cb), cb);
    errors.callback(cb)({ desc: 'Command queue full' });
    assert.deepEqual(got, ['Command queue full']);
    assert.deepEqual(open(), []);
});
test('refused commands never stack their boxes', () => {
    const { shown, errors, open } = boxes();
    for (let i = 0; i < 5; i++) errors.report({ desc: 'Not responding' });
    assert.equal(shown.length, 1);
    // Another reason takes its place.
    errors.report({ desc: 'The radio is paused' });
    assert.deepEqual(open(), ['The radio is paused']);
    // Once it is closed the same reason shows again.
    shown[1].remove();
    errors.report({ desc: 'The radio is paused' });
    assert.equal(shown.length, 3);
    assert.deepEqual(open(), ['The radio is paused']);
});

test('a remote is linked from its second valid frame', () => {
    const link = new LinkFrames();
    const frame = { address: 1234, valid: true };
    assert.equal(link.offer(frame, 1000), null);
    assert.equal(link.offer(frame, 1100), frame);
});
test('an invalid frame is never linked and keeps no candidate', () => {
    const link = new LinkFrames();
    assert.equal(link.offer({ address: 1234, valid: false }, 1000), null);
    assert.equal(link.offer({ address: 1234, valid: false }, 1100), null);
    assert.equal(link.offer({ address: 1234, valid: true }, 1200), null);
});
test('a different address starts over', () => {
    // A corrupted frame that passed the checksum has another address.
    const link = new LinkFrames();
    assert.equal(link.offer({ address: 1234, valid: true }, 1000), null);
    assert.equal(link.offer({ address: 9999, valid: true }, 1100), null);
    const frame = { address: 9999, valid: true };
    assert.equal(link.offer(frame, 1200), frame);
});
test('the second frame must come within the window', () => {
    const link = new LinkFrames();
    assert.equal(link.offer({ address: 1234, valid: true }, 1000), null);
    assert.equal(link.offer({ address: 1234, valid: true }, 1000 + LinkFrames.LINK_WINDOW_MS + 1), null);
    const frame = { address: 1234, valid: true };
    assert.equal(link.offer(frame, 1000 + LinkFrames.LINK_WINDOW_MS + 100), frame);
});

test('the health says how long ago the last issue was', () => {
    const at = (age, ms) => ProtoViews.health({ radioHealth: 'not healthy', lastIssue: 'Gone', issueSeverity: 'warning', issueAge: age, issueTime: 1800000000 }, ms);
    assert.deepEqual(at(0, 0), { radio: 'Not healthy', healthy: false, issue: 'Gone', severity: 'warning', ago: 'just now', time: 1800000000 });
    assert.equal(at(30, 30000).ago, '1 min ago');
    assert.equal(at(3599, 0).ago, '59 min ago');
    assert.equal(at(7200, 0).ago, '2 h ago');
    assert.equal(at(86400, 0).ago, '1 day ago');
    assert.equal(at(3 * 86400, 0).ago, '3 days ago');
});

test('without an issue the health says so, and a disabled radio is no problem', () => {
    assert.deepEqual(ProtoViews.health({ radioHealth: 'healthy', lastIssue: '', issueAge: 0 }, 99999),
        { radio: 'Healthy', healthy: true, issue: 'None', severity: '', ago: '', time: 0 });
    assert.equal(ProtoViews.health({ radioHealth: 'disabled', lastIssue: '', issueAge: 0 }, 0).healthy, true);
});

test('firmware without the health shows none', () => {
    assert.equal(ProtoViews.health({ freeHeap: 1 }, 0), null);
});
