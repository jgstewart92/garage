/* A raw capture is UTF-8 JSON Lines. Nanosecond timestamps stay strings. */
(function (root) {
  'use strict';
  const maxBytes = [0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64];
  const markerKinds = new Set(['disconnect', 'dropped', 'malformed', 'read_error', 'interrupted', 'adapter_status']);
  const integer = (v, lo, hi) => Number.isSafeInteger(v) && v >= lo && v <= hi;
  const timestamp = value => typeof value === 'string' && /^-?\d{1,19}\.\d{9}$/.test(value);

  function validateHeader(h) {
    if (!h || h.format !== 'schedule-can' || h.version !== 1 ||
        typeof h.interface !== 'string' || typeof h.name !== 'string' || typeof h.started !== 'string') {
      throw new Error('Expected a raw CAN log (schedule-can, version 1).');
    }
  }

  function validateFrame(f) {
    if (!f || typeof f !== 'object' || !timestamp(f.ts)) throw new Error('Invalid frame timestamp.');
    if (Object.hasOwn(f, 'kind')) {
      if (!markerKinds.has(f.kind) || (Object.hasOwn(f, 'count') && !integer(f.count, 0, Number.MAX_SAFE_INTEGER)) ||
          (Object.hasOwn(f, 'message') && typeof f.message !== 'string')) throw new Error('Invalid capture marker.');
      return;
    }
    if (!['kernel', 'host'].includes(f.clock) || ['ext', 'fd', 'rtr', 'err'].some(k => typeof f[k] !== 'boolean') ||
        !integer(f.id, 0, f.ext || f.err ? 0x1fffffff : 0x7ff) || !integer(f.flags, 0, 255) ||
        !integer(f.dlc, 0, 15) || !integer(f.len, 0, f.fd ? 64 : 8) ||
        typeof f.data !== 'string' || f.data.length !== 2 * f.len || !/^[\da-f]*$/i.test(f.data) ||
        (f.rtr && (f.len !== 0 || f.fd)) || (!f.fd && f.flags !== 0) ||
        (!f.rtr && !f.fd && f.len !== Math.min(f.dlc, 8)) ||
        (f.fd && (f.len > maxBytes[f.dlc] || (f.dlc > 0 && f.len <= maxBytes[f.dlc - 1]))) ||
        (Object.hasOwn(f, 'adapterMs') && !integer(f.adapterMs, 0, 65535))) throw new Error('Invalid raw CAN frame.');
  }

  function parseLog(text) {
    const lines = text.replace(/^\uFEFF/, '').split(/\r?\n/);
    const frames = [];
    let header;
    if (lines[lines.length - 1] === '') lines.pop();
    for (let i = 0; i < lines.length; i++) {
      try {
        const value = JSON.parse(lines[i]);
        if (i === 0) { validateHeader(value); header = value; }
        else { validateFrame(value); frames.push(value); }
      } catch (error) { throw new Error(`Line ${i + 1}: ${error.message}`); }
    }
    if (!header) throw new Error('Empty CAN log.');
    return {header, frames};
  }

  function encodeLog(header, frames) {
    const h = {...header, format: 'schedule-can', version: 1};
    validateHeader(h);
    const lines = [JSON.stringify(h)];
    for (const f of frames) { validateFrame(f); lines.push(JSON.stringify(f)); }
    return lines.join('\n') + '\n';
  }
  root.ScheduleCAN = {parseLog, encodeLog, validateFrame};
})(globalThis);
