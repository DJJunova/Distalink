// Bridge between the interface and the native host (see contract.d.ts).
//   call(cmd, args) -> Promise   resolves with `result`, rejects with a BridgeError
//   on(event, handler) -> off()  unsolicited events from the host
// Inside WebView2 the messages go through window.chrome.webview; in a plain browser
// the mock backend is loaded instead and speaks the very same protocol.

export class BridgeError extends Error {
  constructor(code, message, cmd) {
    super(message || code);
    this.name = 'BridgeError';
    this.code = code || 'error';
    this.cmd = cmd || '';
  }
}

let transport = null;
let mockDev = null;
let nextId = 1;
const pending = new Map();
const handlers = new Map();

function emit(event, data) {
  const set = handlers.get(event);
  if (!set) return;
  for (const fn of [...set]) {
    try {
      fn(data);
    } catch (err) {
      console.error(`[bridge] handler for "${event}" failed`, err);
    }
  }
}

function receive(raw) {
  let msg = raw;
  if (typeof msg === 'string') {
    try { msg = JSON.parse(msg); } catch { return; }
  }
  if (!msg || typeof msg !== 'object') return;
  if (typeof msg.id === 'number' && pending.has(msg.id)) {
    const entry = pending.get(msg.id);
    pending.delete(msg.id);
    if (msg.ok) entry.resolve(msg.result);
    else entry.reject(new BridgeError(msg.error && msg.error.code, msg.error && msg.error.message, entry.cmd));
    return;
  }
  if (typeof msg.event === 'string') emit(msg.event, msg.data);
}

/** Connects to the host, or loads the mock when there is none. Call once at start-up. */
export async function initBridge() {
  if (transport) return;
  const webview = window.chrome && window.chrome.webview;
  if (webview) {
    webview.addEventListener('message', (e) => receive(e.data));
    transport = { send: (msg) => webview.postMessage(msg) };
    return;
  }
  const { createMockBackend } = await import('./mock-backend.js');
  const mock = await createMockBackend(receive);
  transport = { send: (msg) => mock.send(msg) };
  mockDev = mock.dev;
}

/** true when the interface runs without the native host. */
export const isMock = () => mockDev !== null;

/** Development helpers of the mock backend (null with the real host). */
export const getMockDev = () => mockDev;

export function call(cmd, args) {
  if (!transport) return Promise.reject(new BridgeError('bridge_not_ready', 'Bridge not initialised', cmd));
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject, cmd });
    try {
      transport.send(args === undefined ? { id, cmd } : { id, cmd, args });
    } catch (err) {
      pending.delete(id);
      reject(new BridgeError('send_failed', String((err && err.message) || err), cmd));
    }
  });
}

export function on(event, handler) {
  let set = handlers.get(event);
  if (!set) handlers.set(event, (set = new Set()));
  set.add(handler);
  return () => set.delete(handler);
}
