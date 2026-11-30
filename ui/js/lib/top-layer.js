// Which modal dialog is on top. A modal dialog makes the rest of the page inert: what has to
// stay usable above it (the toasts) must live inside it for as long as it is open. Every
// component that opens a modal dialog says so here.

const stack = [];
const subs = new Set();

function notify() {
  for (const fn of [...subs]) fn();
}

/** To call right after showModal(). */
export function modalOpened(dialog) {
  const at = stack.indexOf(dialog);
  if (at >= 0) stack.splice(at, 1);
  stack.push(dialog);
  notify();
}

/** To call before the dialog closes or leaves the page. */
export function modalClosing(dialog) {
  const at = stack.indexOf(dialog);
  if (at < 0) return;
  stack.splice(at, 1);
  notify();
}

/** The modal dialog in front of the others, or null. */
export function topModal() {
  // (one that went away without a word is forgotten here)
  while (stack.length && !(stack[stack.length - 1].isConnected && stack[stack.length - 1].open)) stack.pop();
  return stack.length ? stack[stack.length - 1] : null;
}

/** Calls `fn` whenever the dialog on top may have changed. Returns an unsubscribe function. */
export function onTopModalChange(fn) {
  subs.add(fn);
  return () => subs.delete(fn);
}
