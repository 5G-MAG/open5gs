#!/usr/bin/env node
/*
 * A mock CHF for the tests of the MB-SMF as consumer of Nchf_ConvergedCharging (TS 32.279 V19.0.0, TS 32.291 V19.7.0).
 *
 * It is for testing only: it is not a charging function and rates nothing. It answers the Create, Update and Release of
 * the charging data resource over HTTP/2 with prior knowledge (no TLS), records every request, and checks what the
 * MB-SMF sends against the tables of TS 32.279 and TS 32.291 (the checks are listed in violations() below; with
 * --strict a violation is answered "400 Bad Request, CHARGING_FAILED"). It can register itself at an NRF as NF type CHF.
 *
 *   node mock-chf.js --port 7790 --log /tmp/chf.jsonl [--nrf http://127.0.0.10:7777] [--strict]
 *        [--create-status 201|400|403|504...] [--create-cause CAUSE] [--update-status 200|...] [--release-status 204|...]
 *        [--delay-ms N] [--features 400000] [--triggers "NAME:CATEGORY,NAME:CATEGORY" | none]
 *
 * GET /_log answers the recorded requests as a JSON array, POST /_reset forgets them. POST /_notify?type=REAUTHORIZATION
 * or ABORT_CHARGING sends a ChargingNotifyRequest to the notifyUri of the last Initial, and answers with the status of
 * the consumer.
 */
'use strict';
const http2 = require('http2');
const fs = require('fs');
const crypto = require('crypto');

const opt = { port: 7790, host: '127.0.0.1', log: null, nrf: null, strict: false, createStatus: 201, createCause: null,
    updateStatus: 200, releaseStatus: 204, delayMs: 0, features: '400000', triggers: undefined, instance: crypto.randomUUID() };
for (let i = 2; i < process.argv.length; i++) {
    const a = process.argv[i];
    const next = () => process.argv[++i];
    if (a === '--port') opt.port = parseInt(next(), 10);
    else if (a === '--host') opt.host = next();
    else if (a === '--log') opt.log = next();
    else if (a === '--nrf') opt.nrf = next();
    else if (a === '--strict') opt.strict = true;
    else if (a === '--create-status') opt.createStatus = parseInt(next(), 10);
    else if (a === '--create-cause') opt.createCause = next();
    else if (a === '--update-status') opt.updateStatus = parseInt(next(), 10);
    else if (a === '--release-status') opt.releaseStatus = parseInt(next(), 10);
    else if (a === '--delay-ms') opt.delayMs = parseInt(next(), 10);
    else if (a === '--features') opt.features = next();
    else if (a === '--triggers') opt.triggers = next();
    else if (a === '--instance') opt.instance = next();
    else { console.error('unknown option ' + a); process.exit(2); }
}

const sessions = new Map();     // ChargingDataRef -> { seq, localSeq, chargingId }
const records = [];
let nextRef = 1;
let lastNotifyUri = null;

function record(rec) {
    records.push(rec);
    if (opt.log) fs.appendFileSync(opt.log, JSON.stringify(rec) + '\n');
}

function has5mbs(features) {
    if (typeof features !== 'string' || features.length < 6) return false;
    const c = parseInt(features[features.length - 6], 16);
    return !Number.isNaN(c) && (c & 4) !== 0;
}

/* What the MB-SMF has to send, per operation: TS 32.279 V19.0.0 tables 6.1.1.2-1 and 6.2.2-1, TS 32.291 V19.7.0 tables
 * 6.1.6.2.1.1-1, 6.1.6.2.1.10-1 and 6.1.6.2.14.6-1 and clause 6.1.3.1 (the paths). */
function violations(op, body, st) {
    const v = [];
    const need = (cond, text) => { if (!cond) v.push(text); };
    need(body && typeof body === 'object', 'no body');
    if (!body || typeof body !== 'object') return v;
    need(body.nfConsumerIdentification && body.nfConsumerIdentification.nodeFunctionality === 'MB_SMF',
        'nfConsumerIdentification.nodeFunctionality is not MB_SMF');
    need(body.nfConsumerIdentification && (body.nfConsumerIdentification.nFName ||
        body.nfConsumerIdentification.nFIPv4Address || body.nfConsumerIdentification.nFIPv6Address),
        'nfConsumerIdentification has none of nFName, nFIPv4Address, nFIPv6Address');
    need(typeof body.invocationTimeStamp === 'string', 'no invocationTimeStamp');
    need(Number.isInteger(body.invocationSequenceNumber), 'no invocationSequenceNumber');
    need(Number.isInteger(body.chargingId), 'no chargingId');
    need(body.subscriberIdentifier === undefined, 'subscriberIdentifier is not a field of 5G MBS session charging');
    need(body.oneTimeEvent === undefined, 'oneTimeEvent is not a field of 5G MBS session charging');
    if (op === 'create') {
        need(body.invocationSequenceNumber === 1, 'the Initial has invocationSequenceNumber ' + body.invocationSequenceNumber);
        need(has5mbs(body.supportedFeatures), 'the Initial does not offer 5MBS_CH (feature 23)');
    } else if (st) {
        need(body.invocationSequenceNumber === st.seq + 1, 'invocationSequenceNumber ' + body.invocationSequenceNumber +
            ' after ' + st.seq);
        need(body.chargingId === st.chargingId, 'chargingId changed during the session');
    }
    const info = body.mBSSessionChargingInformation;
    if (op === 'create' || st === undefined || st.feature5mbs) {
        need(info && info.mBSSessionID && info.mBSServiceType, 'no mBSSessionChargingInformation with mBSSessionID and mBSServiceType');
        if (info) {
            need((op === 'create') === (info.mBSStartTime !== undefined), 'mBSStartTime is for the Initial only');
            need((op === 'release') === (info.mBSEndTime !== undefined), 'mBSEndTime is for the Termination only');
            need(info.mBSStopTime === undefined && info.mBSSessionActivityStatus === undefined,
                'mBSStopTime and mBSSessionActivityStatus are not the names of the OpenAPI');
        }
    }
    for (const mu of body.multipleUnitUsage || []) {
        need(Number.isInteger(mu.ratingGroup), 'multipleUnitUsage without ratingGroup');
        for (const u of mu.usedUnitContainer || []) {
            need(Number.isInteger(u.localSequenceNumber), 'usedUnitContainer without localSequenceNumber');
            if (st && Number.isInteger(u.localSequenceNumber)) {
                need(u.localSequenceNumber === st.localSeq + 1, 'localSequenceNumber ' + u.localSequenceNumber + ' after ' + st.localSeq);
                st.localSeq = u.localSequenceNumber;
            }
            need(u.quotaManagementIndicator === undefined, 'quotaManagementIndicator is set: no quota management is done');
            need(u.triggerTimestamp !== undefined, 'usedUnitContainer without triggerTimestamp');
            need(Number.isInteger(u.time) && u.time >= 0, 'usedUnitContainer without time');
        }
    }
    if (op === 'release') need((body.triggers || []).some(t => t.triggerType === 'FINAL'), 'the Termination has no trigger FINAL');
    return v;
}

function triggersOfAnswer() {
    if (opt.triggers === undefined) return undefined;
    if (opt.triggers === 'none') return [];
    return opt.triggers.split(',').map(s => { const [n, c] = s.split(':'); return { triggerType: n, triggerCategory: c }; });
}

function send(stream, status, headers, body) {
    const h = Object.assign({ ':status': status }, headers || {});
    if (body !== undefined) {
        const text = JSON.stringify(body);
        h['content-type'] = status >= 400 ? 'application/problem+json' : 'application/json';
        h['content-length'] = Buffer.byteLength(text);
        stream.respond(h);
        stream.end(text);
    } else {
        stream.respond(h);
        stream.end();
    }
}

function handle(stream, headers, text) {
    const method = headers[':method'];
    const path = headers[':path'];
    const rec = { time: new Date().toISOString(), method, path, status: null, violations: [] };
    let body;
    if (path === '/_log' && method === 'GET') return send(stream, 200, {}, records);
    if (path === '/_reset' && method === 'POST') { records.length = 0; sessions.clear(); return send(stream, 204); }
    if (path.startsWith('/_notify') && method === 'POST') {
        const type = new URL(path, 'http://x').searchParams.get('type') || 'REAUTHORIZATION';
        if (!lastNotifyUri) return send(stream, 409, {}, { cause: 'no notifyUri was given by an Initial' });
        const u = new URL(lastNotifyUri);
        const c = http2.connect(u.origin);
        c.on('error', e => send(stream, 502, {}, { cause: e.message }));
        const r = c.request({ ':method': 'POST', ':path': u.pathname, 'content-type': 'application/json' });
        let status = 0;
        r.on('response', h => { status = h[':status']; });
        r.on('data', () => {});
        r.on('end', () => { c.close(); record({ time: new Date().toISOString(), op: 'notify', type, status, uri: lastNotifyUri });
            send(stream, 200, {}, { consumerStatus: status }); });
        r.end(JSON.stringify({ notificationType: type }));
        return;
    }
    try { body = text ? JSON.parse(text) : undefined; } catch (e) { rec.violations.push('body is not JSON'); }
    rec.body = body;
    const m = /^\/nchf-convergedcharging\/v3\/chargingdata(?:\/([^/]+)\/(update|release))?$/.exec(path);
    if (!m || method !== 'POST') {
        rec.status = 404;
        record(rec);
        return send(stream, 404, {}, { status: 404, cause: 'RESOURCE_URI_STRUCTURE_NOT_FOUND' });
    }
    const op = m[1] ? m[2] : 'create';
    const st = m[1] ? sessions.get(m[1]) : undefined;
    rec.op = op;
    if (m[1] && !st) rec.violations.push('unknown ChargingDataRef ' + m[1]);
    rec.violations.push(...violations(op, body, st));
    rec.ref = m[1];
    if (op === 'create' && body && body.notifyUri) lastNotifyUri = body.notifyUri;
    else if (op === 'create') rec.violations.push('the Initial has no notifyUri: it is required of session based charging');

    const answer = () => {
        if (opt.strict && rec.violations.length) {
            rec.status = 400;
            record(rec);
            return send(stream, 400, {}, { status: 400, cause: 'CHARGING_FAILED', detail: rec.violations.join('; ') });
        }
        if (op === 'create') {
            if (opt.createStatus !== 201) {
                rec.status = opt.createStatus;
                record(rec);
                return opt.createStatus === 504 && !opt.createCause ? stream.destroy() :
                    send(stream, opt.createStatus, {}, { status: opt.createStatus, cause: opt.createCause || 'CHARGING_FAILED' });
            }
            const ref = String(nextRef++);
            sessions.set(ref, { seq: body.invocationSequenceNumber, localSeq: 0, chargingId: body.chargingId,
                feature5mbs: has5mbs(body.supportedFeatures) && has5mbs(opt.features) });
            rec.status = 201;
            record(rec);
            const rsp = { invocationTimeStamp: new Date().toISOString().replace(/\.\d+Z$/, 'Z'),
                invocationSequenceNumber: body.invocationSequenceNumber, supportedFeatures: opt.features };
            const t = triggersOfAnswer();
            if (t !== undefined) rsp.triggers = t;
            const authority = (opt.host.includes(':') ? '[' + opt.host + ']' : opt.host) + ':' + opt.port;
            return send(stream, 201, { location: 'http://' + authority +
                '/nchf-convergedcharging/v3/chargingdata/' + ref }, rsp);
        }
        const status = op === 'update' ? opt.updateStatus : opt.releaseStatus;
        if (status >= 400) {
            rec.status = status;
            record(rec);
            return send(stream, status, {}, { status, cause: 'CHARGING_FAILED' });
        }
        st.seq = body.invocationSequenceNumber;
        rec.status = status;
        record(rec);
        if (op === 'release') {
            sessions.delete(m[1]);
            return send(stream, 204);
        }
        const rsp = { invocationTimeStamp: new Date().toISOString().replace(/\.\d+Z$/, 'Z'),
            invocationSequenceNumber: body.invocationSequenceNumber };
        const t = triggersOfAnswer();
        if (t !== undefined) rsp.triggers = t;
        return send(stream, 200, {}, rsp);
    };
    if (opt.delayMs) setTimeout(answer, opt.delayMs); else answer();
}

const server = http2.createServer();
server.on('stream', (stream, headers) => {
    const chunks = [];
    stream.on('data', c => chunks.push(c));
    stream.on('end', () => handle(stream, headers, Buffer.concat(chunks).toString()));
    stream.on('error', () => {});
});
server.on('error', e => { console.error(e.message); process.exit(1); });

/* The registration at the NRF as NF type CHF (TS 29.510 Nnrf_NFManagement), with the heartbeat the NRF asks for */
function nrfRequest(method, path, body) {
    return new Promise((resolve, reject) => {
        const u = new URL(opt.nrf);
        const session = http2.connect(u.origin, { rejectUnauthorized: false });
        session.on('error', reject);
        const req = session.request({ ':method': method, ':path': path, 'content-type': method === 'PATCH' ?
            'application/json-patch+json' : 'application/json' });
        const chunks = [];
        let status = 0;
        req.on('response', h => { status = h[':status']; });
        req.on('data', c => chunks.push(c));
        req.on('end', () => { session.close(); resolve({ status, body: Buffer.concat(chunks).toString() }); });
        req.on('error', reject);
        if (body !== undefined) req.write(JSON.stringify(body));
        req.end();
    });
}

async function register() {
    const profile = {
        nfInstanceId: opt.instance, nfType: 'CHF', nfStatus: 'REGISTERED', ipv4Addresses: [opt.host],
        chfInfo: {},
        nfServices: [{
            serviceInstanceId: '1', serviceName: 'nchf-convergedcharging',
            versions: [{ apiVersionInUri: 'v3', apiFullVersion: '3.3.0' }], scheme: 'http', nfServiceStatus: 'REGISTERED',
            ipEndPoints: [{ ipv4Address: opt.host, port: opt.port }], supportedFeatures: opt.features,
        }],
    };
    const r = await nrfRequest('PUT', '/nnrf-nfm/v1/nf-instances/' + opt.instance, profile);
    console.log('NRF registration: ' + r.status);
    let hb = 10;
    try { hb = JSON.parse(r.body).heartbeatTimer || hb; } catch (e) { /* none */ }
    setInterval(() => nrfRequest('PATCH', '/nnrf-nfm/v1/nf-instances/' + opt.instance,
        [{ op: 'replace', path: '/nfStatus', value: 'REGISTERED' }]).catch(() => {}), Math.max(1, hb / 2) * 1000);
    const bye = () => nrfRequest('DELETE', '/nnrf-nfm/v1/nf-instances/' + opt.instance).finally(() => process.exit(0));
    process.on('SIGTERM', bye);
    process.on('SIGINT', bye);
}

server.listen(opt.port, opt.host, () => {
    console.log('mock CHF listening on ' + opt.host + ':' + opt.port + ' instance ' + opt.instance);
    if (opt.nrf) register().catch(e => console.error('NRF registration failed: ' + e.message));
});
