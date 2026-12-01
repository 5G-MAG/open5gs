#!/usr/bin/env node
/*
 * The consumer of the MB-SMF in tests/mbs-chf/run.sh: it creates and releases an MBS session through Nmbsmf_MBSSession
 * (TS 29.532) the way the MBSF does, and checks what the mock CHF recorded (TS 32.279 V19.0.0 clause 5.2.2.2.2 and 5.2.2.2.3:
 * the Charging Data Request [Initial] at the start of the MBS session, [Termination] at its end).
 *   driver.js <scenario> <service id> <MB-SMF host:port> <mock CHF host:port>
 */
'use strict';
const http2 = require('http2');
const [, , scenario, serviceId, smfAddr, chfAddr] = process.argv;

function h2(addr, method, path, body) {
    return new Promise((resolve, reject) => {
        const c = http2.connect('http://' + addr);
        c.on('error', reject);
        const headers = { ':method': method, ':path': path };
        if (body !== undefined) headers['content-type'] = 'application/json';
        const r = c.request(headers);
        const chunks = [];
        let status = 0, rh = {};
        r.on('response', h => { status = h[':status']; rh = h; });
        r.on('data', d => chunks.push(d));
        r.on('end', () => { c.close(); const text = Buffer.concat(chunks).toString();
            let json; try { json = text ? JSON.parse(text) : undefined; } catch (e) { /* not JSON */ }
            resolve({ status, headers: rh, text, json }); });
        r.on('error', reject);
        r.setTimeout(30000, () => { r.close(); reject(new Error('no answer from ' + addr)); });
        if (body !== undefined) r.write(JSON.stringify(body));
        r.end();
    });
}

const sleep = ms => new Promise(r => setTimeout(r, ms));
let failed = 0;
function check(cond, text) {
    if (!cond) { failed++; console.log('  FAIL ' + text); } else console.log('  ok   ' + text);
}

async function chfLog() {
    const r = await h2(chfAddr, 'GET', '/_log');
    return r.json || [];
}

async function create() {
    return h2(smfAddr, 'POST', '/nmbsmf-mbssession/v1/mbs-sessions', {
        mbsSession: { serviceType: 'BROADCAST', tmgiAllocReq: true, ingressTunAddrReq: true } });
}

function release(location) {
    const path = new URL(location, 'http://x').pathname;
    return h2(smfAddr, 'DELETE', path);
}

const ops = (log, op) => log.filter(r => r.op === op);
const clean = rs => rs.every(r => !r.violations || r.violations.length === 0);

async function main() {
    const t0 = Date.now();
    const created = await create();
    console.log('  Create answered ' + created.status + ' after ' + (Date.now() - t0) + ' ms');

    if (scenario === 'denied') {
        const log = await chfLog();
        check(ops(log, 'create').length === 1 && ops(log, 'create')[0].status === 403, 'the CHF was asked and answered 403');
        check(created.status >= 400, 'the Create of the MBS session is refused (' + created.status + ')');
        check(ops(log, 'create')[0].violations.length === 0, 'the Initial had no violation: ' + JSON.stringify(ops(log, 'create')[0].violations));
        return;
    }
    if (scenario === 'upf-refuses') {
        // the MB-UPF takes one MBS session: the first is charged and goes on, the second is refused after its Initial
        check(created.status === 201, 'the first MBS session is created (' + created.status + ')');
        const second = await create();
        check(second.status >= 400, 'the second is refused by the MB-UPF (' + second.status + ')');
        await sleep(1500);
        let log = await chfLog();
        check(ops(log, 'create').length === 2, 'both had an Initial: the MB-UPF is selected after it');
        check(ops(log, 'release').length === 1 && ops(log, 'release')[0].status === 204,
            'the charging session of the refused MBS session was terminated');
        const r = await release(created.headers.location);
        check(r.status === 204, 'the first is released (' + r.status + ')');
        await sleep(1500);
        log = await chfLog();
        check(ops(log, 'release').length === 2, 'and terminated');
        check(clean(log.filter(x => x.op)), 'no request of the MB-SMF had a violation');
        return;
    }
    if (scenario === 'no-chf-terminate') {
        check(created.status === 504, 'the Create of the MBS session is refused with 504 (' + created.status + ')');
        check(created.json && created.json.cause === 'TARGET_NF_NOT_REACHABLE', 'with the cause TARGET_NF_NOT_REACHABLE (' + created.text + ')');
        return;
    }
    check(created.status === 201, 'the Create of the MBS session is answered 201');
    if (created.status !== 201) { console.log('  ' + created.text); return; }
    const location = created.headers.location;

    if (scenario === 'chf-off') {
        const r = await release(location);
        check(r.status === 204, 'the release is answered 204 (' + r.status + ')');
        await sleep(500);
        check((await chfLog()).length === 0, 'the CHF was not asked: smf.mbsCharging has no chf');
        return;
    }
    if (scenario === 'shutdown') {
        await sleep(500);
        const log = await chfLog();
        check(ops(log, 'create').length === 1, 'one Initial reached the CHF; the MB-SMF is stopped without releasing the session');
        return;
    }

    if (scenario === 'no-chf-continue') {
        const r = await release(location);
        check(r.status === 204, 'the release is answered 204 (' + r.status + ')');
        return;
    }

    await sleep(500);
    let log = await chfLog();
    const init = ops(log, 'create');
    if (scenario === 'not-applicable') {
        check(init.length === 1 && init[0].status === 403, 'the CHF was asked once and answered CHARGING_NOT_APPLICABLE');
        const r = await release(location);
        check(r.status === 204, 'the release is answered 204');
        await sleep(500);
        log = await chfLog();
        check(ops(log, 'release').length === 0, 'no Termination: there is no charging session');
        return;
    }
    check(init.length === 1, 'one Initial reached the CHF');
    if (init.length !== 1) return;
    const b = init[0].body;
    check(init[0].violations.length === 0, 'the Initial has no violation: ' + JSON.stringify(init[0].violations));
    check(init[0].status === 201, 'the CHF accepted the Initial');
    check(b.invocationSequenceNumber === 1, 'invocationSequenceNumber 1');
    check(b.mBSSessionChargingInformation && b.mBSSessionChargingInformation.mBSServiceType === 'BROADCAST', 'mBSServiceType BROADCAST');
    check(/nchf-convergedcharging\/v3\/mbs-charging-notify\//.test(b.notifyUri || ''), 'notifyUri ' + b.notifyUri);
    check(b.nfConsumerIdentification && b.nfConsumerIdentification.nodeFunctionality === 'MB_SMF', 'the consumer is an MB_SMF');

    if (scenario === 'reauth') {
        const n = await h2(chfAddr, 'POST', '/_notify?type=REAUTHORIZATION');
        check(n.json && n.json.consumerStatus === 204, 'the MB-SMF answers the notification 204');
        await sleep(1500);
        log = await chfLog();
        const up = ops(log, 'update');
        check(up.length === 1 && up[0].violations.length === 0, 'an Update followed, without violation: ' + JSON.stringify(up.map(u => u.violations)));
        check(up.length === 1 && up[0].body.triggers && up[0].body.triggers.some(t => t.triggerType === 'FORCED_REAUTHORISATION'),
            'with the trigger FORCED_REAUTHORISATION');
        check(up.length === 1 && up[0].body.invocationSequenceNumber === 2, 'invocationSequenceNumber 2');
    }
    if (scenario === 'abort') {
        const n = await h2(chfAddr, 'POST', '/_notify?type=ABORT_CHARGING');
        check(n.json && n.json.consumerStatus === 204, 'the MB-SMF answers the notification 204');
        await sleep(1500);
        log = await chfLog();
        const rel = ops(log, 'release');
        check(rel.length === 1 && rel[0].status === 204 && rel[0].violations.length === 0, 'the charging session was terminated, without violation');
        const r = await release(location);
        check(r.status === 204, 'the MBS session was still there: the release is answered 204 (' + r.status + ')');
        await sleep(1000);
        log = await chfLog();
        check(ops(log, 'release').length === 1, 'no second Termination');
        return;
    }

    const t1 = Date.now();
    const r = await release(location);
    check(r.status === 204, 'the release is answered 204 (' + r.status + ') after ' + (Date.now() - t1) + ' ms');
    await sleep(1500);
    log = await chfLog();
    const rel = ops(log, 'release');
    check(rel.length === 1, 'one Termination reached the CHF');
    if (scenario === 'release-error') {
        check(rel.length === 1 && rel[0].status === 500, 'the CHF answered the Termination 500');
        const again = await create();
        check(again.status === 201, 'the MB-SMF is intact: another MBS session is created (' + again.status + ')');
        if (again.status === 201) check((await release(again.headers.location)).status === 204, 'and released');
        return;
    }
    if (rel.length === 1) {
        check(rel[0].violations.length === 0, 'the Termination has no violation: ' + JSON.stringify(rel[0].violations));
        check(rel[0].status === 204, 'the CHF accepted the Termination');
        check(rel[0].body.mBSSessionChargingInformation && rel[0].body.mBSSessionChargingInformation.mBSEndTime, 'mBSEndTime is set');
        check(rel[0].body.chargingId === b.chargingId, 'the same chargingId as the Initial');
        const mu = (rel[0].body.multipleUnitUsage || [])[0];
        check(mu && mu.ratingGroup === 1 && mu.usedUnitContainer && mu.usedUnitContainer.length >= 1, 'used units of the rating group 1');
        console.log('  Termination: ' + JSON.stringify(rel[0].body.multipleUnitUsage));
    }
    check(clean(log.filter(r => r.op)), 'no request of the MB-SMF had a violation');
}

main().then(() => process.exit(failed ? 1 : 0), e => { console.log('  FAIL ' + e.message); process.exit(1); });
